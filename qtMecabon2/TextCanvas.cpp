//#include "textcanvas.h"

//TextCanvas::TextCanvas()
//{

//}

// TextCanvas.cpp
#include "TextCanvas.h"
#include "PdfRdTxt.h"
#include "Globals.h"
#include <QDateTime>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProgressDialog>
#include "MisreadContextRule.h"
#include <QCryptographicHash>
#include <QUuid>
#include "decodefileautoencoding.h"
#include "TextEditorStrings.h"
#include "SettingsDialog.h"
#include "mainwindow.h"
#include "InfoWindow.h"
#include <QFontMetrics>
#include <QStringDecoder>
#include <QMessageBox>
#include <QProcess>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QTimer>
#include <QEventLoop>
#include <QMutex>
#include <QMutexLocker>
#include <QLockFile>
#include <QTextStream>
#include <QPainter>
#include <QStyleOptionButton>
#include <QFont>
#include <QPoint>
#include <algorithm>  // ✅ ← 正しいスペル
#include <functional>
#include <cmath>
#include <limits>
#include <QString>
#include <QRegularExpression>
#include <QShortcut>
#include <QFileDialog>
#include <QApplication>
#include <QMainWindow>
#include "SharedQueue.h"
#include "PlayState.h"
#include "ProfileManager.h"
#include "MecabDllWrapper.h"
#include "VoiceVoxCoreWrapper.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include "PlaybackThread.h"
#include "WakatiCorrectionWidget.h"
#include "ContextReadingDb.h"
#include "VocabularyDb.h"
#include "KanaConverter.h"
#include "Jumanpp.h"

//using namespace PlayStateController;
extern QString portaudioVersion();


class MainWindow;

QVector<WakatiCorrectionWidget::NBestCandidate> runNBestAnalysis(const QString& rawText, int N);

class SelectableCandidateLabel final : public QLabel
{
public:
    using QLabel::QLabel;
    std::function<void()> clickAction;

protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        QLabel::mouseReleaseEvent(event);
        if (event->button() == Qt::LeftButton && selectedText().isEmpty() && clickAction)
            clickAction();
    }
};

namespace {

QString jumanReferenceAnalysis(const QString& text)
{
    const QString raw = getRawOutputJumanpp(text);
    if (raw.trimmed().isEmpty()) return {};

    QStringList tokens;
    QString currentSurface;
    const QStringList lines = raw.split(u'\n', Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        if (line.trimmed() == QStringLiteral("EOS")) break;
        const QStringList fields = line.split(u' ', Qt::SkipEmptyParts);
        if (fields.size() < 2 || fields[0].startsWith(u'*')) continue;
        if (fields[0] == QStringLiteral("@")) {
            if (fields.size() >= 3 && !currentSurface.isEmpty())
                tokens.append(QStringLiteral("（別候補 %1）").arg(fields[2]));
            continue;
        }
        currentSurface = fields[0];
        tokens.append(QStringLiteral("%1［%2］").arg(fields[0], fields[1]));
    }
    return tokens.join(QStringLiteral(" / "));
}

struct AutoCorpusEmission {
    QString targetSurface;
    QString correctReading;
    QString block;
};

QString normalizedCorpusReading(QString reading)
{
    reading.remove(u' ');
    reading.remove(QChar(0x3000));
    return KanaConverter::hiraganaToKatakana(reading);
}

bool appendKanaProperNounToAiDictionary(const QString& surface, const QString& reading)
{
    const QString path = ProfileManager::aiOutputDictPath();
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(5000)) return false;

    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&file);
        while (!in.atEnd()) {
            const QString line = in.readLine();
            if (line.startsWith(surface + u',')) {
                lock.unlock();
                return true;
            }
        }
        file.close();
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (!file.open(QIODevice::Append | QIODevice::Text)) {
        lock.unlock();
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QStringLiteral("%1,1288,1288,9000,名詞,固有名詞,一般,*,*,*,%1,%2,%2,*,*")
               .arg(surface, reading)
        << Qt::endl;
    file.close();
    lock.unlock();
    qInfo() << "[AutoCorpus/kana-proper] staged dictionary entry" << surface << reading;
    return true;
}

// Return one mecab-cost-train block only when the selected path has a valid
// reading/pronunciation for every token and contains the exact target span.
// A single unknown token makes the whole sentence unsafe as training data.
QString confirmedAutoCorpusBlock(const WakatiCorrectionWidget::NBestCandidate& candidate,
                                 const QString& targetSurface,
                                 const QString& correctReading)
{
    if (targetSurface.isEmpty() || correctReading.isEmpty()
        || candidate.surfaces.isEmpty()
        || candidate.surfaces.size() != candidate.features.size())
        return {};

    static const QRegularExpression kanaProperPattern(QStringLiteral("^[ァ-ヶー・]{2,}$"));
    QStringList tokenReadings;
    QStringList corpusFeatures = candidate.features;
    QVector<QPair<QString, QString>> kanaUnknowns;
    tokenReadings.reserve(candidate.features.size());
    for (int i = 0; i < candidate.features.size(); ++i) {
        const QStringList fields = candidate.features[i].split(u',');
        const bool unknown = candidate.unknownFlags.value(i, false)
            || fields.size() <= 8 || fields[7].isEmpty() || fields[7] == QStringLiteral("*")
            || fields[8].isEmpty() || fields[8] == QStringLiteral("*");
        if (unknown) {
            const QString surface = candidate.surfaces[i];
            if (!kanaProperPattern.match(surface).hasMatch()) return {};
            const QString reading = normalizedCorpusReading(surface);
            QString comparableSurface = surface;
            QString comparableReading = reading;
            comparableSurface.remove(u'・');
            comparableReading.remove(u'・');
            if (normalizedCorpusReading(comparableSurface) != comparableReading) return {};
            corpusFeatures[i] = QStringLiteral("名詞,固有名詞,一般,*,*,*,%1,%2,%2,*,*")
                                    .arg(surface, reading);
            tokenReadings.append(reading);
            kanaUnknowns.append({surface, reading});
        } else {
            tokenReadings.append(normalizedCorpusReading(fields[7]));
        }
    }

    const QString expectedReading = normalizedCorpusReading(correctReading);
    bool exactTargetFound = false;
    for (int first = 0; first < candidate.surfaces.size() && !exactTargetFound; ++first) {
        QString surface;
        QString reading;
        for (int last = first; last < candidate.surfaces.size(); ++last) {
            surface += candidate.surfaces[last];
            reading += tokenReadings[last];
            if (surface == targetSurface && reading == expectedReading) {
                exactTargetFound = true;
                break;
            }
            if (!targetSurface.startsWith(surface)) break;
        }
    }
    if (!exactTargetFound) return {};

    // The next dictionary build imports ai_output_dict.csv before cost training,
    // so these nodes are known when this corpus block is consumed.
    for (const auto& unknown : kanaUnknowns) {
        if (!appendKanaProperNounToAiDictionary(unknown.first, unknown.second)) return {};
    }

    QString block;
    for (int i = 0; i < candidate.surfaces.size(); ++i)
        block += candidate.surfaces[i] + u'\t' + corpusFeatures[i] + u'\n';
    block += QStringLiteral("EOS\n");
    return block;
}

int appendConfirmedAutoCorpus(const QVector<AutoCorpusEmission>& candidates)
{
    if (candidates.isEmpty()) return 0;
    static QMutex autoCorpusMutex;
    QMutexLocker lock(&autoCorpusMutex);

    const QString seedDir = QDir(ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder)
                                .filePath(QStringLiteral("seed"));
    QDir().mkpath(seedDir);
    const QString corpusPath = QDir(seedDir).filePath(QStringLiteral("autocorpus.txt"));

    QLockFile fileLock(corpusPath + QStringLiteral(".lock"));
    fileLock.setStaleLockTime(30000);
    if (!fileLock.tryLock(5000)) return 0;

    QString existing;
    QFile input(corpusPath);
    if (input.open(QIODevice::ReadOnly | QIODevice::Text))
        existing = QString::fromUtf8(input.readAll());

    const QString connectionName = QStringLiteral("autocorpus_balance_%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
    db.setDatabaseName(QDir(ProfileManager::misreadReportDir())
                           .filePath(QStringLiteral("nbest_training.sqlite")));
    if (!db.open()) {
        fileLock.unlock();
        QSqlDatabase::removeDatabase(connectionName);
        return 0;
    }
    QSqlQuery schema(db);
    const bool schemaOk = schema.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS autocorpus_output_counts("
        "target_surface TEXT NOT NULL,correct_reading TEXT NOT NULL,output_count INTEGER NOT NULL DEFAULT 0,"
        "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,PRIMARY KEY(target_surface,correct_reading))"))
        && schema.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS autocorpus_output_blocks("
        "block_sha256 TEXT PRIMARY KEY,target_surface TEXT NOT NULL,correct_reading TEXT NOT NULL,"
        "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
    if (!schemaOk) {
        db.close();
        fileLock.unlock();
        QSqlDatabase::removeDatabase(connectionName);
        return 0;
    }

    QVector<AutoCorpusEmission> accepted;
    QSet<QString> acceptedHashes;
    QHash<QString, int> batchAcceptedCounts;
    for (AutoCorpusEmission candidate : candidates) {
        candidate.correctReading = normalizedCorpusReading(candidate.correctReading);
        if (candidate.block.isEmpty() || candidate.targetSurface.isEmpty()
            || candidate.correctReading.isEmpty() || existing.contains(candidate.block))
            continue;
        const QString blockHash = QString::fromLatin1(
            QCryptographicHash::hash(candidate.block.toUtf8(), QCryptographicHash::Sha256).toHex());
        if (acceptedHashes.contains(blockHash)) continue;
        QSqlQuery duplicate(db);
        duplicate.prepare(QStringLiteral(
            "SELECT 1 FROM autocorpus_output_blocks WHERE block_sha256=?"));
        duplicate.addBindValue(blockHash);
        if (duplicate.exec() && duplicate.next()) continue;

        QSet<QString> knownReadings;
        knownReadings.insert(candidate.correctReading);
        QSqlQuery vocab(db);
        vocab.prepare(QStringLiteral(
            "SELECT readings FROM auto_collection_vocabulary WHERE surface=? AND enabled=1"));
        vocab.addBindValue(candidate.targetSurface);
        if (vocab.exec() && vocab.next()) {
            const QStringList readings = vocab.value(0).toString().split(u'/', Qt::SkipEmptyParts);
            for (const QString& reading : readings)
                knownReadings.insert(normalizedCorpusReading(reading.trimmed()));
        }
        QSqlQuery learned(db);
        learned.prepare(QStringLiteral(
            "SELECT DISTINCT correct_reading FROM imports WHERE target_surface=? AND correct_reading<>''"));
        learned.addBindValue(candidate.targetSurface);
        if (learned.exec()) {
            while (learned.next())
                knownReadings.insert(normalizedCorpusReading(learned.value(0).toString()));
        }
        QHash<QString, int> counts;
        for (const QString& reading : knownReadings) counts.insert(reading, 0);
        QSqlQuery countQuery(db);
        countQuery.prepare(QStringLiteral(
            "SELECT correct_reading,output_count FROM autocorpus_output_counts WHERE target_surface=?"));
        countQuery.addBindValue(candidate.targetSurface);
        if (countQuery.exec()) {
            while (countQuery.next())
                counts[normalizedCorpusReading(countQuery.value(0).toString())] = countQuery.value(1).toInt();
        }
        for (auto it = counts.begin(); it != counts.end(); ++it) {
            const QString key = candidate.targetSurface + QChar(0x001f) + it.key();
            it.value() += batchAcceptedCounts.value(key, 0);
        }
        if (counts.size() > 1) {
            int minimum = (std::numeric_limits<int>::max)();
            for (int count : counts) minimum = qMin(minimum, count);
            // A rare reading may genuinely occur only a few times.  Do not let
            // that starve the common reading before it has enough examples to
            // learn stable contexts.  After the common reading reaches the
            // floor, keep it below roughly twice the least represented reading.
            constexpr int stableReadingFloor = 20;
            const int maximumAllowed = qMax(stableReadingFloor, minimum * 2 + 1);
            if (counts.value(candidate.correctReading, 0) >= maximumAllowed) {
                qInfo() << "[AutoCorpus/balance] skipped majority"
                        << candidate.targetSurface << candidate.correctReading
                        << counts.value(candidate.correctReading) << "minimum" << minimum;
                continue;
            }
        }
        acceptedHashes.insert(blockHash);
        accepted.append(candidate);
        const QString acceptedKey = candidate.targetSurface + QChar(0x001f) + candidate.correctReading;
        batchAcceptedCounts[acceptedKey] += 1;
    }
    if (accepted.isEmpty()) {
        db.close();
        fileLock.unlock();
        QSqlDatabase::removeDatabase(connectionName);
        return 0;
    }

    QFile output(corpusPath);
    if (!output.open(QIODevice::Append | QIODevice::Text)) {
        qWarning() << "[AutoCorpus/confirmed] cannot open" << corpusPath << output.errorString();
        db.close();
        fileLock.unlock();
        QSqlDatabase::removeDatabase(connectionName);
        return 0;
    }
    if (!existing.isEmpty() && !existing.endsWith(u'\n')) output.write("\n");
    db.transaction();
    bool metadataOk = true;
    for (const AutoCorpusEmission& candidate : accepted) {
        output.write(candidate.block.toUtf8());
        const QString blockHash = QString::fromLatin1(
            QCryptographicHash::hash(candidate.block.toUtf8(), QCryptographicHash::Sha256).toHex());
        QSqlQuery blockInsert(db);
        blockInsert.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO autocorpus_output_blocks(block_sha256,target_surface,correct_reading) "
            "VALUES(?,?,?)"));
        blockInsert.addBindValue(blockHash);
        blockInsert.addBindValue(candidate.targetSurface);
        blockInsert.addBindValue(candidate.correctReading);
        metadataOk = blockInsert.exec() && metadataOk;
        QSqlQuery countUpdate(db);
        countUpdate.prepare(QStringLiteral(
            "INSERT INTO autocorpus_output_counts(target_surface,correct_reading,output_count,updated_at) "
            "VALUES(?,?,1,CURRENT_TIMESTAMP) ON CONFLICT(target_surface,correct_reading) DO UPDATE SET "
            "output_count=output_count+1,updated_at=CURRENT_TIMESTAMP"));
        countUpdate.addBindValue(candidate.targetSurface);
        countUpdate.addBindValue(candidate.correctReading);
        metadataOk = countUpdate.exec() && metadataOk;
    }
    if (metadataOk) db.commit(); else db.rollback();
    output.close();
    db.close();
    fileLock.unlock();
    QSqlDatabase::removeDatabase(connectionName);
    qInfo() << "[AutoCorpus/confirmed] appended" << accepted.size() << corpusPath;
    return accepted.size();
}

QString autoCorpusBlockForReading(const QString& text, const QString& targetSurface,
                                  const QString& correctReading, int nbest = 10)
{
    QString plainText = text;
    plainText.remove(u' ');
    plainText.remove(QChar(0x3000));
    const auto candidates = runNBestAnalysis(plainText, nbest);
    for (const auto& candidate : candidates) {
        const QString block = confirmedAutoCorpusBlock(candidate, targetSurface, correctReading);
        if (!block.isEmpty()) return block;
    }
    return {};
}

} // namespace

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

#include <algorithm>
#include <QFile>
#include <QtConcurrent>
#include <QGuiApplication>
#include <QMenu>
#include <QClipboard>
#include <QStandardPaths>
#include <QDir>
#include <QInputDialog>
#include "WebNovelFetchDialog.h"
#include <QLineEdit>
#include <QDialog>
#include <QCheckBox>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QLabel>
#include <QTableWidget>
#include <QHeaderView>
#include <QPushButton>
#include <QHBoxLayout>
#include <QProxyStyle>
#include <QSpinBox>
#include <QComboBox>
#include <QTextEdit>
#include <QGroupBox>

QStringConverter::Encoding encodingFromCodePage(int codePage);

QString TextCanvas::defaultVocabPath() {
	return ProfileManager::vocabDbPath();
}


const TextEditorStrings g_editor_strings;

//int scrollOffset = 0;  // クラスのprivateメンバとして定義
//int hScrollOffset = 0;  // クラスのprivateメンバとして定義

//constexpr qint64 CLUSTER_SIZE = 4096;  // 1クラスタ = 4KB

TextCanvas::TextCanvas(QWidget* parent)
    : QWidget(parent), editorFont("Meiryo", 14), vScroll(new QScrollBar(Qt::Vertical, this)), hScroll(new QScrollBar(Qt::Horizontal, this)),
		VocabDb_( defaultVocabPath()),
        confirmDb_(ProfileManager::confirmDbPath())
 {
    setFocusPolicy(Qt::StrongFocus);
    vScroll->setGeometry(width() - vScroll->sizeHint().width(), 0, vScroll->sizeHint().width(), height() - hScroll->sizeHint().height());
    hScroll->setGeometry(0, height() - hScroll->sizeHint().height(), width() - vScroll->sizeHint().width(), hScroll->sizeHint().height());
    setMinimumWidth(300);  // 例：600px に固定

#if 0
    connect(vScroll, &QScrollBar::valueChanged, this, [this](int value) {
//        scrollOffset = value;
        scrollOffset = std::clamp(value, 0, vScroll->maximum());
qDebug() << "vScroll  value:" << value << " vScroll->maximum():" << vScroll->maximum() << " scrollOffset:" << scrollOffset;
        loadLinesAround(scrollOffset);
//        loadCluster();
        update();
    });
#else
    connect(vScroll, &QScrollBar::valueChanged, this, [this](int value) {
        int lineHeight = QFontMetrics(editorFont).height();
        int visibleLines = height() / lineHeight;
        int maxScroll = std::max(0, vScroll->maximum() - visibleLines + 1);
        scrollOffset = std::clamp(value, 0, maxScroll);
        loadLinesAroundBinary(scrollOffset);
        // スクロールは表示位置だけを変更する。
        // cursorLine を scrollOffset に同期すると、起動時に復元したカーソルが
        // ホイール操作だけで表示領域の先頭行へ飛んでしまう。
        update();
    });
#endif
    connect(hScroll, &QScrollBar::valueChanged, this, [this](int value) {
        hScrollOffset = value;
        update();
    });
    // ショートカット接続例（コンストラクタなどに）
    QShortcut* saveShortcut = new QShortcut(QKeySequence::Save, this);
    connect(saveShortcut, &QShortcut::activated, this, [this]() {
        if (!filePath.isEmpty()) {
            if (safeOverwriteToFile(filePath)) {
                modifiedCount = 0;
            }
        } else {
            saveFileAs();  // 新規ファイルなら名前を付けて保存
        }
        updateWindowTitle();  //
    });
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
    // Ctrl+R: Pause中のハイライト箇所を確認キューに登録
    QShortcut* registerShortcut = new QShortcut(QKeySequence("Ctrl+R"), this);
    connect(registerShortcut, &QShortcut::activated, this, &TextCanvas::registerCurrentSelectionToConfirmDb);
#endif

    // Ctrl+Ins: Pause中のハイライト箇所（前文含む）を誤読レポートに追加
    // （旧Ctrl+Shift+Rは3キー同時押しで押しにくいとの声のため、カーソルキー付近にあり
    //   「レポート挿入」のイメージにも合うCtrl+Insに変更）
    QShortcut* misreadReportShortcut = new QShortcut(QKeySequence("Ctrl+Ins"), this);
    connect(misreadReportShortcut, &QShortcut::activated, this, &TextCanvas::exportMisreadReport);

    QShortcut* saveAsShortcut = new QShortcut(QKeySequence("Ctrl+Shift+S"), this);
    connect(saveAsShortcut, &QShortcut::activated, this, &TextCanvas::saveFileAs);
    QAction* findAction = new QAction(tr("検索..."), this);
    findAction->setShortcut(QKeySequence::Find);  // Ctrl+F
    addAction(findAction);  // ショートカットとして動作
    connect(findAction, &QAction::triggered, this, &TextCanvas::showFindDialog);
        // カーソル点滅タイマー
    cursorTimer = new QTimer(this);
    cursorTimer->setInterval(500);
    connect(cursorTimer, &QTimer::timeout, this, [this]() {
        cursorVisible = !cursorVisible;
        // ★ 常時0.5秒ごとの全体update()はpaintEventの全行再描画を誘発しCPU負荷が大きかった
        // （一時停止中・非フォーカス時も止まらず動き続けていた）。カーソル行だけを再描画する。
        QFontMetrics metrics(editorFont);
        int lineHeight = metrics.height();
        int visibleIndex = cursorLine - scrollOffset;
        if (visibleIndex >= 0) {
            update(QRect(0, lineHeight * visibleIndex, width(), lineHeight));
        }
    });
    cursorTimer->start();

    // Pause時にcursorLine位置を保存、Play/Stop時にクリア
    connect(&PlayStateManager::instance(), &PlayStateManager::playStateChanged,
            this, [this](PlayState s) {
        if (s == PlayState::Pause) {
            atPausedPosition_ = false;  // 新規Pauseなので「戻った直後」状態はリセット
            pausedCursorLine = cursorLine;
            qDebug() << "[pauseSnapshot] pausedCursorLine=" << pausedCursorLine;
            // ★ 以前はcurrentPlayingHistoryIndex（PlaybackThreadがリングバッファに書き込んだ
            // 時点のindex。実際に耳に聞こえる再生とはバッファ分ズレ得る）にhistoryカーソルと
            // 反転表示の両方を合わせに行っていたが、目で見た反転位置と誤読レポート対象が
            // 一致しない原因になっていた。
            // 今は逆方向に同期する：cursorLine（実際に画面で反転表示されている行＝ユーザーが
            // 見て判断する基準）はここでは一切変更せず、historyカーソルの方をcursorLineに
            // 合わせる（合成先読み分の最新pushではなく、画面に見えている行を基準にする）。
            int idx = playbackHistory.findIndexForLine(cursorLine);
            if (idx >= 0) {
                playbackHistory.setCurrentIndex(idx);
            }
            // ★ Key_Right（returnToPausedPosition）でこの瞬間の反転位置へ戻れるように
            // 記録しておく。Up/Down履歴ナビでcurrentIndexが動いても、この値自体は
            // 次にPauseするまで変わらない。
            pausedHistoryIndex_ = idx;
            setFocus();  // フォーカスを奪って矢印キー/ホイールを受け取れるようにする
        } else if (s == PlayState::Stop || s == PlayState::PreStop) {
            pausedCursorLine = -1;
            pausedHistoryIndex_ = -1;
            playbackHistory.clear();
        }
    });

    zoomHoverTimer = new QTimer(this);
    zoomHoverTimer->setSingleShot(true);
    zoomHoverTimer->setInterval(2000);  // 2秒
    connect(zoomHoverTimer, &QTimer::timeout, this, &TextCanvas::activateZoomButtons);

	menuHoverTimer = new QTimer(this);
	menuHoverTimer->setInterval(2000); // 2秒
	menuHoverTimer->setSingleShot(true);
	connect(menuHoverTimer, &QTimer::timeout, this, [this]() {
		if (hoveringMenuArea) {
			menuButtonVisible = true;
			update();
		}
	});

    setAcceptDrops(true);
    setMouseTracking(true);
    updateWindowTitle();  //

}

TextCanvas::~TextCanvas()
{
    qDebug() << "TextCanvas deleted at:" << this;
}

QSize TextCanvas::sizeHint() const {
    int baseHeight = 300;
    int scrollHeight = hScroll->isVisible() ? hScroll->sizeHint().height() : 0;
    return QSize(400, baseHeight + scrollHeight);
//    return QSize(400, 300);
}

#if 1
void TextCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    int scrollWidth = vScroll->sizeHint().width();
#if 1
    int scrollHeight = hScroll->isVisible() ? hScroll->sizeHint().height() : 0;
    vScroll->setGeometry(width() - scrollWidth, 0, scrollWidth, height() - scrollHeight);
    hScroll->setGeometry(0, height() - scrollHeight, width() - scrollWidth, scrollHeight);
#else
#if 1
    int scrollHeight = hScroll->isVisible() ? hScroll->sizeHint().height() : 0;
    vScroll->setGeometry(width() - scrollWidth, 0, scrollWidth, height() - scrollHeight);
    hScroll->setGeometry(0, height() - hScroll->sizeHint().height(), width() - scrollWidth, hScroll->sizeHint().height());
#else
    int scrollHeight = hScroll->isVisible() ? hScroll->sizeHint().height() : 0;

    vScroll->setGeometry(width() - scrollWidth, 0, scrollWidth, height() - scrollHeight);
    hScroll->setGeometry(0, height() - hScroll->sizeHint().height(), width() - scrollWidth, hScroll->sizeHint().height());
#endif
#endif
    if (!initialResizeHandled && height() > 0) {
        initialResizeHandled = true;

        // 正確な visibleLines を取得できる
        buildLinesFromFileAsync();  // または startAsyncLoadIfReady();
    }
    loadLinesAroundBinary(scrollOffset);
}
#else
void TextCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    int scrollWidth = vScroll->sizeHint().width();
    int scrollHeight = hScroll->sizeHint().height();
    vScroll->setGeometry(width() - scrollWidth, 0, scrollWidth, height() - scrollHeight);
    hScroll->setGeometry(0, height() - scrollHeight, width() - scrollWidth, scrollHeight);

//    if (!filePath.isEmpty()) {
//        QFile file(filePath);
//        if (file.open(QIODevice::ReadOnly)) {
//            fileSize = file.size();
//            vScroll->setRange(0, 200000);
//            vScroll->setRange(0, std::max(0LL, fileSize / CLUSTER_SIZE - 1));
//        }
//    }
    loadLinesAround(scrollOffset);
//    loadCluster();
}
#endif

bool TextCanvas::isReady() const {
    return !lines.empty();
}

int TextCanvas::totalLines() const {
    return static_cast<int>(lines.size());
}

void TextCanvas::setFile(const QString& path, int codePage)
{   const SettingValues& settings = ProfileManager::instance().settings();

    if (asyncBusy) {
        // ✅ 必須：中断要求を出す
        asyncAbortRequested = true;
        // 今回のリクエストを予約（pending）
        pendingFilePath = path;
        pendingCodePage = codePage;
        loadPending = true;
	    qDebug() << "setFile asyncBusy =" << asyncBusy << "asyncAbortRequested =" << asyncAbortRequested;
        return;  // 🔁 非同期完了後に再呼び出しさせる
    }
    filePath = path;
    titleOverride_.clear();  // 実ファイルを開いたら、Web小説取得等のタイトル上書きは解除
    fileCodePage = (codePage == 0) ? detectFileCodePage(path) : codePage;

           // 🔴 一時的に内容をクリアして「空白の状態」で表示を更新
    lines.clear();
    lineBuffer.clear();
    cursorLine = 0;
    cursorColumn = 0;
    maxLineLenSeen_ = 0;
    modifiedCount = 0;
    setCursor(Qt::BusyCursor);  // 🔴 砂時計カーソル
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    update();  // これで次のpaintEventは空白で描画される

       // 対象ファイルが履歴にあれば、カーソル位置を覚えておく（非同期開始より前に設定）
    if (pendingJumpLine >= 0) {
        // ブックマークジャンプ指定行がある場合はMRU復元より優先する
        cursorLine = pendingJumpLine;
        pendingJumpLine = -1;
        qDebug() << "[setFile] restored cursorLine (bookmark) =" << cursorLine;
    } else {
        for (int i = 0; i < settings.oper.mruFiles.size(); ++i) {
            if (settings.oper.mruFiles[i].filePath == path) {
                cursorLine = settings.oper.mruFiles[i].lastLine;
                qDebug() << "[setFile] restored cursorLine =" << cursorLine;
                break;
            }
        }
    }

    if (initialResizeHandled && !filePath.isEmpty()) {
           // 🔄 非同期でファイル読み込み開始（cursorLine 設定済み）
		buildLinesFromFileAsync();
	}

    // Web小説取得由来のファイル（{作品名}.resume.json が同フォルダに存在）を開いた場合、
    // 取得ダイアログを自動で開く（続きの取得をワンクリックで再開できるように）。
    // 起動時のセッション復元・MRU・ブックマークから開いた場合も、setFile() 経由なのでここで一括対応。
    // ※ systemDictionaryBuildFolder との一致は問わず、開いた/ドロップしたファイル自身の
    //   フォルダに resume.json があるかどうかだけで判定する。
    {
        const QFileInfo pathInfo(path);
        const QString safeTitle = pathInfo.completeBaseName();
        const QString resumePath = pathInfo.absolutePath() + "/" + safeTitle + ".resume.json";
        if (QFile::exists(resumePath)) {
            auto* dlg = new WebNovelFetchDialog(this, this, safeTitle);
            webFetchDialog_ = dlg;
            dlg->show();
        }
    }
#if 0
    for (const auto& info : sessionHistory) {
        if (info.filePath == path) {
            cursorLine = info.lastCursorLine;
            loadLinesAroundBinary(cursorLine);
            update();  // これで次のpaintEventは空白で描画される
            break;
        }
    }
#endif
    TextCanvas::updateWindowTitle(true);
}

void TextCanvas::buildLinesFromFileAsync()
{
//qDebug() << "asyncAbortRequested addr =" << (const void*)(&this->asyncAbortRequested)
//         << "value =" << static_cast<int>(this->asyncAbortRequested.load());
//    qDebug() << "asyncAbortRequested addr =" << static_cast<const void*>(&this->asyncAbortRequested);
    asyncBusy = true;
    asyncAbortRequested = false;
    const QString path = filePath;
    const int codePage = fileCodePage;
	QPointer<TextCanvas> safeThis = this;
	MainWindow* mainWindow = qobject_cast<MainWindow*>(this->window());
//	QPointer<MainWindow> safeMain = mainWindow;

    QtConcurrent::run([safeThis, path, codePage]() {
	    if (!safeThis) return;  // ✅ delete されていたら nullptr なので安全に return
        // 🔐 スレッド内で強制的に false に戻す（レースコンディション対策）
    qDebug() << "buildLinesFromFileAsync(): enter" << safeThis;
 //       safeThis->asyncAbortRequested = false;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            QMetaObject::invokeMethod(safeThis, [safeThis]() {
                if (safeThis) safeThis->asyncBusy = false;
            }, Qt::QueuedConnection);
            return;
        }

        QByteArray raw = file.readAll();
		const int targetLine = safeThis->cursorLine;
		const int visibleLines = safeThis->height() / QFontMetrics(safeThis->editorFont).height();
		const int triggerLine = targetLine + (visibleLines / 2);
qDebug() << "height=" << safeThis->height()
         << "lineHeight=" << QFontMetrics(safeThis->editorFont).height()
         << "visibleLines=" << visibleLines;

//        std::deque<Line> parsedLines;
        std::vector<Line> parsedLines;
//        parsedLines.reserve(20000);  // 予想される最大行数
		parsedLines.clear();  // reserve(20000) はやめて一旦小さいまま運用
		qint64 offset = 0;
        int lineIndex = 0;
        // PDF/Web取得テキストと同程度の幅に揃える。画面上だけの折り返しではなく
        // 論理行として分割することで、表示と読み上げ位置を一致させる。
        constexpr int kImportedTextLineWidth = 30;
        LineEnding detectedEnding = LineEnding::LF;
        bool triggeredDisplay = false;

        while (offset < raw.size()) {
			QPointer<TextCanvas> safeThis2 = safeThis;
		    if (!safeThis2) return;  // ✅ delete されていたら nullptr なので安全に return
			if (safeThis->isAsyncAbortRequested()) {
				qDebug() << "読み込み中断";
				return;
			}
            int lineEnd = offset;
            if (safeThis2->asyncAbortRequested)
            {       qDebug() << "asyncAbortRequested::" <<
                    QString::number(safeThis2->asyncAbortRequested, 16) <<
                    "offset::" << offset <<
                    "raw.size()::" << raw.size();

                return;
            }
                   // 改行位置検出
            while (lineEnd < raw.size() && raw[lineEnd] != '\r' && raw[lineEnd] != '\n') {
                ++lineEnd;
            }

                   // 改行終端の長さを決定（\r, \n, \r\n）
            int eolLen = 0;
            if (lineEnd < raw.size()) {
                if (raw[lineEnd] == '\r' && (size_t)lineEnd + 1 < raw.size() && raw[(int)lineEnd + 1] == '\n') {
                    detectedEnding = LineEnding::CRLF;
                    eolLen = 2;
                } else if (raw[lineEnd] == '\r') {
                    detectedEnding = LineEnding::CR;
                    eolLen = 1;
                } else {
                    detectedEnding = LineEnding::LF;
                    eolLen = 1;
                }
            }

//            int length = lineEnd - offset;
//            QByteArray lineData = raw.mid(offset, length);
            int length = lineEnd - offset;
            if (length < 0 || offset + length > raw.size()) {
                qDebug() << "❌ Invalid range: offset:" << offset << " length:" << length;
                    return;
            }

            // 安全な lineData 生成（SSOやスタック破壊を回避）
            QByteArray lineData(raw.constData() + offset, length);
//            qDebug() << "lineData.size:" << lineData.size() <<
//                "asyncAbortRequested:" << safeThis->asyncAbortRequested <<
//                "offset:" << offset <<
//                "length:" << length;

            QString text;
			#if 1
            switch (codePage) {
            case 65001: text = QString::fromUtf8(lineData); break;
            case 932:   text = QString::fromLocal8Bit(lineData); break;
            case 1200:  text = QString::fromUtf16(reinterpret_cast<const char16_t*>(lineData.constData()), lineData.size() / 2); break;
            case 1201:  text = QStringDecoder(QStringDecoder::Utf16BE).decode(lineData); break;
            default:    text = QString::fromUtf8(lineData); break;
            }
			#else
			text = QString("TEMP");
			#endif
//qDebug() << "asyncAbortRequested addr =" << static_cast<const void*>(&safeThis2->asyncAbortRequested)
//         << " value =" << static_cast<int>(safeThis2->asyncAbortRequested);
//qDebug() << "asyncAbortRequested addr =" << (const void*)(&safeThis2->asyncAbortRequested)
//         << "value =" << static_cast<int>(safeThis2->asyncAbortRequested.load());
//            qDebug() << "asyncAbortRequested:" << safeThis2->asyncAbortRequested;

            if (text.isEmpty()) {
                Line line;
                line.type = LineType::Inserted;
                line.originalLineIndex = lineIndex++;
                line.updatedText.clear();
                parsedLines.push_back(std::move(line));
            } else {
                for (int column = 0; column < text.size(); column += kImportedTextLineWidth) {
                    Line line;
                    line.type = LineType::Inserted;
                    line.originalLineIndex = lineIndex++;
                    line.updatedText = text.mid(column, kImportedTextLineWidth);
                    parsedLines.push_back(std::move(line));
                }
            }
            offset += length + eolLen;
            if (!triggeredDisplay && parsedLines.size() > static_cast<size_t>(triggerLine + 2)) {
                triggeredDisplay = true;
                QMetaObject::invokeMethod(safeThis, [safeThis, previewLines = parsedLines, detectedEnding, visibleLines, kImportedTextLineWidth]() mutable {
                    if (!safeThis) return;
                    safeThis->lines = previewLines;
                    safeThis->maxLineLenSeen_ = kImportedTextLineWidth;
                    safeThis->fileLineEnding = detectedEnding;
					safeThis->scrollOffset = std::max(0, safeThis->cursorLine - (visibleLines / 2));
                    safeThis->cursorColumn = 0;
                    safeThis->loadLinesAroundBinary(safeThis->scrollOffset);
                    safeThis->update();
                }, Qt::QueuedConnection);
            }
        }

//        QPointer<TextCanvas> safeThis = this;
//        QMetaObject::invokeMethod(safeThis, [safeThis, parsedLines = std::move(parsedLines), detectedEnding]() mutable {
//		QMetaObject::invokeMethod(safeThis, [=]() mutable {
			QMetaObject::invokeMethod(safeThis, [safeThis, parsedLines = std::move(parsedLines), detectedEnding, kImportedTextLineWidth]() mutable {
				QPointer<TextCanvas> safeThis3 = safeThis;
		        if (!safeThis3) return;
                safeThis->lines = std::move(parsedLines);
                safeThis->maxLineLenSeen_ = kImportedTextLineWidth;
                safeThis->fileLineEnding = detectedEnding;
                safeThis->scrollOffset = 0;
//                cursorLine = 0;   setfile でセットしてる
                safeThis->cursorColumn = 0;
                safeThis->loadLinesAroundBinary(safeThis->scrollOffset);
                int lineHeight = QFontMetrics(safeThis->editorFont).height();
                int visibleLines = safeThis->height() / lineHeight;
                // setRange()で旧ファイル(多くの場合より長い)由来のvScroll値が新しい
                // maximumを超えていると、Qtが自動的に値をクランプしてvalueChanged()を
                // 同期発火させる。このシグナルはStop/Pause中にcursorLineをスクロール位置に
                // 追随させる接続（コンストラクタ参照）につながっており、ここでブロックせずに
                // 発火すると、直前にMRU等から正しく復元したcursorLineがクランプ後の値で
                // 上書きされてしまう（再生開始位置が壊れ、最悪ファイル末尾扱いで即座に
                // 再生が止まるバグの原因になる）。ensureCursorVisible()と同様にブロックする。
                safeThis->vScroll->blockSignals(true);
                safeThis->vScroll->setRange(0, std::max(0, static_cast<int>(safeThis->lines.size()) - visibleLines));
                safeThis->vScroll->setPageStep(visibleLines);
                safeThis->vScroll->blockSignals(false);
                bool center = safeThis->pendingJumpCenter;
                safeThis->pendingJumpCenter = false;
                safeThis->ensureCursorVisible(center);  // ← ココで表示スクロール位置を cursorLine に合わせる（ブックマークジャンプ時は画面中央に）
                safeThis->unsetCursor();              // 🔵 カーソルを通常に戻す
                safeThis->update();
                safeThis->asyncBusy = false;
    qDebug() << "buildLinesFromFileAsync(): exit" << safeThis;
                if (safeThis->loadPending) {
                    safeThis->loadPending = false;
                    safeThis->setFile(safeThis->pendingFilePath, safeThis->pendingCodePage);  // ✅ 非同期完了後に実行
                }            }, Qt::QueuedConnection);
//				safeThis->setAsyncBusy(false);

				MainWindow* mw = safeThis->mainWindow();  // ← メンバー関数から取得
				if (mw && mw->waitingForClose && !mw->userCancelledWaiting) {
					if (mw->waitingBox)
						mw->waitingBox->close();

					mw->close();  // 自動で終了
				}
    });
}

#if 0
#if 1
void TextCanvas::setFile(const QString& path, int codePage)
{
    filePath = path;
    if (wakatiWidget_) wakatiWidget_->setCurrentFilePath(path);
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;

    fileSize = file.size();

           // コードページ判定（0なら自動検出）
    fileCodePage = (codePage == 0) ? detectFileCodePage(filePath) : codePage;
    if (fileCodePage == -1) {
        QMessageBox::warning(this, tr("文字コードエラー"),
                             tr("このファイルは対応していない文字コード形式です。"));
        return;
    }

           // スクロール範囲の更新（別スレッドで行数だけカウント）
    QtConcurrent::run([this]() {
        QFile file(this->filePath);
        if (!file.open(QIODevice::ReadOnly)) return;

        QTextStream in(&file);
        int lineCount = 0;
        while (!in.atEnd()) {
            in.readLine();
            ++lineCount;
        }

        QMetaObject::invokeMethod(this, [this, lineCount]() {
                vScroll->setRange(0, std::max(0, lineCount - 1));
            }, Qt::QueuedConnection);
    });

           // 以前の offsetIndex は不要なので削除
    if (offsetIndex) {
        delete offsetIndex;
        offsetIndex = nullptr;
    }

    offsetIndex = new LineOffsetIndex(this);
    connect(offsetIndex, &LineOffsetIndex::offsetsReady,
            this, &TextCanvas::onOffsetsReady);

    offsetIndex->startAsyncBuild(filePath, fileCodePage);

           // 編集行リスト初期化（※offsetsReady後に本構築される）
    lines.clear();
    lineBuffer.clear();
    scrollOffset = 0;
    cursorLineIndex = 0;

    update(); // 仮再描画（onOffsetsReadyでも再描画される）
}
#else
void TextCanvas::setFile(const QString& path) {
    filePath = path;
    QFile file(filePath);
    if (file.open(QIODevice::ReadOnly)) {
        fileSize = file.size();
//        vScroll->setRange(0, std::max(0LL, fileSize / CLUSTER_SIZE - 1));
        vScroll->setRange(0, 200000);
    }
    loadLinesAround(scrollOffset);
//    loadCluster();
    update();
}
#endif
#endif

#if 0
void TextCanvas::loadLinesAround(int startLine) {
    lineBuffer.clear();
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;

    QTextStream in(&file);
    int currentLine = 0;

    while (!in.atEnd() && currentLine < startLine) {
        in.readLine();  // スキップ
        ++currentLine;
    }

           // そこから N行だけ読み込む（画面表示分）
    int linesToRead = height() / QFontMetrics(editorFont).height() + 1;
    while (!in.atEnd() && linesToRead-- > 0) {
        lineBuffer.append(in.readLine());
    }

           // 横幅再計算（省略なし）
    QFontMetrics metrics(editorFont);
    int maxWidth = 0;
    for (const QString& line : lineBuffer) {
        maxWidth = std::max(maxWidth, metrics.horizontalAdvance(line));
    }
    int visibleWidth = std::max(1, width() - vScroll->sizeHint().width());
    hScroll->setRange(0, std::max(0, maxWidth - visibleWidth));
    hScroll->setPageStep(visibleWidth);
}

#if 0
#if 1
void TextCanvas::loadCluster() {
    lineBuffer.clear();

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;

    qint64 offset = scrollOffset * CLUSTER_SIZE;
    file.seek(offset);

    QByteArray raw = file.read(CLUSTER_SIZE * 2);  // 少し多めに読む

           // UTF-8の途中バイト（継続バイト）をスキップして、文字境界に合わせる
    int validStart = 0;
    while (validStart < raw.size() && (raw[validStart] & 0xC0) == 0x80) {
        ++validStart;
    }

    QString text = QString::fromUtf8(raw.mid(validStart));
    lineBuffer = text.split('\n');

           // 横スクロールバーの範囲を再計算
    QFontMetrics metrics(editorFont);
    int maxWidth = 0;
    for (const QString& line : lineBuffer) {
        maxWidth = std::max(maxWidth, metrics.horizontalAdvance(line));
    }
    int visibleWidth = std::max(1, width() - vScroll->sizeHint().width());
    hScroll->setRange(0, std::max(0, maxWidth - visibleWidth));
    hScroll->setPageStep(visibleWidth);
}
#else
void TextCanvas::loadCluster() {
    lineBuffer.clear();
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;
    qint64 offset = scrollOffset * CLUSTER_SIZE;
    file.seek(offset);

    QTextStream in(&file);
    int linesRead = 0;
    while (!in.atEnd() && linesRead < 200) {
        QString line = in.readLine();
        lineBuffer.append(line);
        ++linesRead;
    }

           // 横スクロール範囲の設定
    QFontMetrics metrics(editorFont);
    int maxWidth = 0;
    for (const QString& line : lineBuffer) {
        maxWidth = std::max(maxWidth, metrics.horizontalAdvance(line));
    }
    int visibleWidth = std::max(1, width() - vScroll->sizeHint().width());
    hScroll->setRange(0, std::max(0, maxWidth - visibleWidth));
    hScroll->setPageStep(visibleWidth);
    qDebug() << "loadCluster  canvas visible?" << this->isVisible() << " size:" << size();
}
#endif
#endif
#endif

void TextCanvas::scrollBy(int delta) {
    int newVal = scrollOffset + delta;
    newVal = std::clamp(newVal, 0, vScroll->maximum());
    vScroll->setValue(newVal);
}

#if 1
// 分割版の TextCanvas::keyPressEvent と関連関数（ヘッダに対応する宣言を追加すること）

void TextCanvas::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
        qDebug() << "[KeyDiag] TextCanvas::keyPressEvent key=" << event->key()
                 << "focusWidget=" << QApplication::focusWidget()
                 << "hasFocus=" << hasFocus()
                 << "linesEmpty=" << lines.empty() << "cursorLine=" << cursorLine
                 << "playState=" << (int)PlayStateManager::instance().getPlayState();
    }
    if (lines.empty() || cursorLine < 0 || cursorLine >= static_cast<int>(lines.size())) return;

    if (event->key() == Qt::Key_Escape) {
        if (selecting) {
            selecting = false;
            update();
        }
        return;
    }
    if ( event->modifiers() & Qt::ControlModifier ) {
        if (event->key() == Qt::Key_V) {
            handlePaste();
            modifiedCount++;
            updateWindowTitle();  //
            return;
        } else if (event->key() == Qt::Key_Z) {
            handleUndo();
            if ( modifiedCount > 0 )
            {   modifiedCount--;
                updateWindowTitle();  //
            }
            return;
        }
          // Ctrl+C コピー処理
//        if (event->key() == Qt::Key_C && event->modifiers() & Qt::ControlModifier)
        else if (event->key() == Qt::Key_C) {
            copySelectedTextToClipboard();
            return;
        }
        else if (event->key() == Qt::Key_A) {
            selectAll();
            return;
        }
        else if (event->key() == Qt::Key_Y) {
            handleRedo();
            modifiedCount++;
            updateWindowTitle();  //
            return;
        }
//        loadLinesAroundBinary(scrollOffset);
//        return;
    }
    if (handleTextInput(event)) return;
    if (handleNavigationKeys(event)) return;
    if (handleEditingKeys(event)) return;
    if (event->key() == Qt::Key_Shift) {
        if (selecting) {
            selecting = false;
            update();  // 選択反転解除
        }
        return;  // 他に処理しないならここで抜けてもOK
    }
    QWidget::keyPressEvent(event);
    ensureCursorVisible();
    update();
}

bool TextCanvas::handleTextInput(QKeyEvent* event)
{
    QString insertedText = event->text();

    if (insertedText.isEmpty() || insertedText.at(0).unicode() < 0x20 || insertedText.at(0).unicode() == 0x7F) {
        if (event->key() == Qt::Key_Tab) {
            insertTextAtCursor("    ");  // タブは4スペース固定
//            modifiedCount++;
            return true;
        }
        return false;
    }

    if (cursorLine >= lines.size())
        return false;

    Line& line = lines[cursorLine];
    if (line.updatedText.isEmpty())
        line.updatedText = getEffectiveLineText(cursorLine);

    QString& currentText = line.updatedText;

    EditAction action;
    action.line = cursorLine;
    action.column = cursorColumn;
    action.text.clear();

    if (insertMode) {
        action.type = EditType::Insert;
        action.text = insertedText;
    } else {
        action.type = EditType::Overwrite;

               // 上書き対象文字列を保存
        for (int i = 0; i < insertedText.length(); ++i) {
            if (cursorColumn + i < currentText.length())
                action.text += currentText.at(cursorColumn + i);
            else
                break;
        }
    }

    pushUndo(action);  // 変更前にUndo記録

           // 実際のテキスト挿入処理
    for (QChar c : insertedText) {
        if (insertMode) {
            currentText.insert(cursorColumn, c);
        } else {
            if (cursorColumn < currentText.length())
                currentText[cursorColumn] = c;
            else
                currentText.append(c);
        }
        cursorColumn++;
    }

    ensureCursorVisible();
    updateHorizontalScroll();
    update();
    modifiedCount++;
    updateWindowTitle();  //
    return true;
}

bool TextCanvas::handleEditingKeys(QKeyEvent* event)
{
//    Line& line = lines[cursorLine];
//    QString& currentText = (line.updatedText.isEmpty() ? lineBuffer[cursorLine] : line.updatedText);

    switch (event->key()) {
    case Qt::Key_Backspace:
        return handleBackspace();
    case Qt::Key_Delete:
        return handleDelete();
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return handleReturn();
    case Qt::Key_Insert:
        insertMode = !insertMode;
        update();
        return true;
    default:
        return false;
    }
}

bool TextCanvas::handleBackspace()
{
    if (selecting) {
        deleteSelectedText();  // 複数行にも対応済み
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

    if (cursorLine >= lines.size())
        return false;

    Line& line = lines[cursorLine];
    if (line.updatedText.isEmpty())
        line.updatedText = getEffectiveLineText(cursorLine);

    QString& currentText = line.updatedText;

           // 通常：1文字削除
    if (cursorColumn > 0) {
        EditAction action;
        action.type   = EditType::Delete;
        action.line   = cursorLine;
        action.column = cursorColumn - 1;
        action.text   = currentText.mid(cursorColumn - 1, 1);
        pushUndo(action);

        currentText.remove(cursorColumn - 1, 1);
        cursorColumn--;
        update();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

           // 行頭で Backspace：前の行と結合
    if (cursorLine > 0) {
        Line& prevLine = lines[cursorLine - 1];
        if (prevLine.updatedText.isEmpty())
            prevLine.updatedText = getEffectiveLineText(cursorLine - 1);

        if (line.updatedText.isEmpty())
            line.updatedText = getEffectiveLineText(cursorLine);

        QString& prevText = prevLine.updatedText;
        QString& thisText = line.updatedText;

               // Undo登録（結合前の状態を保存）
        EditAction action;
        action.type   = EditType::Delete;
        action.line   = cursorLine - 1;
        action.column = prevText.length();
        action.text   = prevText + "\n" + thisText;
        pushUndo(action);

        cursorColumn = prevText.length();
        prevText += thisText;
        lines.erase(lines.begin() + cursorLine);
        cursorLine--;

        loadLinesAroundBinary(scrollOffset);
        update();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

           // 行頭で1行目 → 何もしない
    return false;
}


bool TextCanvas::handleDelete()
{
    if (selecting) {
        deleteSelectedText();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

    if (cursorLine >= lines.size())
        return false;

    Line& line = lines[cursorLine];
    if (line.updatedText.isEmpty())
        line.updatedText = getEffectiveLineText(cursorLine);

    QString& text = line.updatedText;
    cursorColumn = std::min(cursorColumn, static_cast<int>(text.length()));

           // ① 通常の文字削除
    if (cursorColumn < text.length()) {
        EditAction action = {
            EditType::Delete,
            cursorLine,
            cursorColumn,
            text.mid(cursorColumn, 1)
        };
        pushUndo(action);

        text.remove(cursorColumn, 1);
        update();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

           // ② 行末で Delete → 次の行と結合（改行削除）
    if (cursorColumn == text.length() && cursorLine + 1 < lines.size()) {
        Line& nextLine = lines[cursorLine + 1];
        if (nextLine.updatedText.isEmpty())
            nextLine.updatedText = getEffectiveLineText(cursorLine + 1);

        QString& nextText = nextLine.updatedText;

        QString fullText = text + "\n" + nextText;

        EditAction action = {
            EditType::Delete,
            cursorLine,
            cursorColumn,
            fullText
        };
        pushUndo(action);

        text += nextText;
        lines.erase(lines.begin() + cursorLine + 1);

        loadLinesAroundBinary(scrollOffset);
        update();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
    }

           // ③ 最終行末尾など：何もしない
    return false;
}

void TextCanvas::copySelectedTextToClipboard()
{
    if (!selecting || lines.empty()) return;

    int startLine = selectionStartLine;
    int startCol  = selectionStartColumn;
    int endLine   = selectionEndLine;
    int endCol    = selectionEndColumn;

    if (startLine > endLine || (startLine == endLine && startCol > endCol)) {
        std::swap(startLine, endLine);
        std::swap(startCol, endCol);
    }

    QString copied;

    for (int line = startLine; line <= endLine; ++line) {
        QString lineText = getEffectiveLineText(line);
        if (lineText.isEmpty()) continue;

        int from = (line == startLine) ? startCol : 0;
        int to   = (line == endLine) ? endCol : lineText.length();

        if (from < lineText.length() && from < to) {
            copied += lineText.mid(from, to - from);
        }

        if (line != endLine)
            copied += '\n';
    }

    QClipboard* clipboard = QGuiApplication::clipboard();
    clipboard->setText(copied);
}

bool TextCanvas::handleReturn()
{
    if (cursorLine >= lines.size())
        return false;

    Line& line = lines[cursorLine];
    if (line.updatedText.isEmpty())
        line.updatedText = getEffectiveLineText(cursorLine);

    if (!insertMode) {
//        QString lineText = getEffectiveLineText(cursorLine);
//        bool atLineEnd = cursorColumn >= lineText.length();
        bool atLastLine = cursorLine == lines.size() - 1;

        if (atLastLine) {
            Line newLine;
            newLine.type = LineType::Inserted;  // または適切な型に応じて設定
            newLine.originalLineIndex = -1;
            newLine.byteOffset = -1;
            newLine.nextByteOffset = -1;
            newLine.updatedText = "";
            lines.push_back(newLine);
            EditAction action;
            action.type = EditType::Insert;
            action.line = cursorLine;
            action.column = cursorColumn;
            action.text = "";
            action.extra = "";  // 行末の残りを復元のために保持
            pushUndo(action);
            ++cursorLine;
            cursorColumn = 0;
        } else {    // 上書きモード：次の行へ移動（Undo不要）
            ++cursorLine;
            cursorColumn = 0;
        }
        ensureCursorVisible();
        update();
        modifiedCount++;
        updateWindowTitle();  //
        return true;
//        return false;  // 最終行なら移動不可
    }

           // 挿入モード：行を分割して新しい行を作成
    QString before = line.updatedText.left(cursorColumn);
    QString after  = line.updatedText.mid(cursorColumn);

           // Undo登録：改行＋次行作成をまとめて扱う
    EditAction action;
    action.type = EditType::Insert;
    action.line = cursorLine;
    action.column = cursorColumn;
    action.text = "\n";
    action.extra = after;  // 行末の残りを復元のために保持
    pushUndo(action);

    line.updatedText = before;

    Line newLine;
    newLine.type = LineType::Inserted;
    newLine.updatedText = after;
    lines.insert(lines.begin() + cursorLine + 1, newLine);

    cursorLine++;
    cursorColumn = 0;

    ensureCursorVisible();
    modifiedCount++;
    updateWindowTitle();  //
    update();
    return true;
}

bool TextCanvas::handleNavigationKeys(QKeyEvent* event)
{
    const bool isShift = event->modifiers() & Qt::ShiftModifier;
    const bool isctrl = event->modifiers() & Qt::ControlModifier;
    bool moved = false;

    if (isShift && !selecting) {
        selectionStartLine = cursorLine;
        selectionStartColumn = cursorColumn;
        selecting = true;
    }

    int prevCursorLine = cursorLine;  // スクロール判断用に保持

    // Key_Right以外の移動系キーが押されたら、「ポーズ位置に戻った直後」状態を解除する
    // （このあとKey_Rightを押しても、また最初にポーズ位置へ戻る動作に戻す）。
    if (event->key() != Qt::Key_Right) {
        atPausedPosition_ = false;
    }

    switch (event->key()) {
    case Qt::Key_Left:
        if (cursorColumn > 0) {
            --cursorColumn;
            moved = true;
        } else if (cursorLine > 0) {
            --cursorLine;
            cursorColumn = getEffectiveLineText(cursorLine).length();
            moved = true;
        }
        break;

    case Qt::Key_Right:
        if (atPausedPosition_) {
            // 既にポーズ位置へ戻っている状態でもう一度Key_Right → 再生再開の合図
            atPausedPosition_ = false;
            emit resumePlaybackRequested();
            return true;
        }
        if (returnToPausedPosition()) {
            atPausedPosition_ = true;
            return true;
        }
        if (cursorColumn < getEffectiveLineText(cursorLine).length()) {
            ++cursorColumn;
            moved = true;
        } else if (cursorLine + 1 < lines.size()) {
            ++cursorLine;
            cursorColumn = 0;
            moved = true;
        }
        break;

    case Qt::Key_Up:
        if (historyNavigateOnKey(-1)) {
            return true;
        }
        if (cursorLine > 0) {
            --cursorLine;
            cursorColumn = std::min(cursorColumn, getLineLength(cursorLine));
            moved = true;
        }
        break;

    case Qt::Key_Down:
        if (historyNavigateOnKey(+1)) {
            return true;
        }
        if (cursorLine + 1 < totalLines()) {
            ++cursorLine;
            cursorColumn = std::min(cursorColumn, getLineLength(cursorLine));
            moved = true;
        }
        break;

    case Qt::Key_PageUp:
    case Qt::Key_PageDown: {
        int visibleLines = height() / fontMetrics().height();
        int delta = (event->key() == Qt::Key_PageUp) ? -visibleLines : visibleLines;
        int total = totalLines();
        if (total == 0) return false;

        cursorLine = std::clamp(cursorLine + delta, 0, total - 1);
        cursorColumn = std::min(cursorColumn, getLineLength(cursorLine));

        selecting = isShift;
        if (selecting) {
            selectionEndLine = cursorLine;
            selectionEndColumn = cursorColumn;
        }

        scrollOffset = std::clamp(cursorLine - visibleLines / 2, 0, std::max(0, total - visibleLines));
        loadLinesAroundBinary(scrollOffset);
        update();
        return true;
    }

    case Qt::Key_Home:
        if (isctrl) {
            cursorLine = 0;
            cursorColumn = 0;
        } else {
            cursorColumn = 0;
        }
        selecting = isShift;
        if (selecting) {
            selectionEndLine = cursorLine;
            selectionEndColumn = cursorColumn;
        }
        loadLinesAroundBinary(scrollOffset);
        update();
        return true;

    case Qt::Key_End:
        if (isctrl) {
            cursorLine = totalLines() - 1;
        }
        cursorColumn = getLineLength(cursorLine);
        selecting = isShift;
        if (selecting) {
            selectionEndLine = cursorLine;
            selectionEndColumn = cursorColumn;
        }
        loadLinesAroundBinary(scrollOffset);
        update();
        return true;

    default:
        return false;
    }

           // ↓↓↓ スクロール位置がずれていたら、lineBuffer を再読み込み
    if (moved) {
        int visibleLines = height() / fontMetrics().height();
        if (cursorLine < scrollOffset) {
            scrollOffset = cursorLine;
            if (scrollOffset < 0) scrollOffset = 0;
            loadLinesAroundBinary(scrollOffset);
        } else if (cursorLine >= scrollOffset + visibleLines - 1) {
            scrollOffset = cursorLine - visibleLines + 2;
            if (scrollOffset < 0) scrollOffset = 0;
            loadLinesAroundBinary(scrollOffset);
        }
        qDebug() << "↓ key: cursorLine=" << cursorLine
                 << " scrollOffset=" << scrollOffset
                 << " visibleLines=" << visibleLines
                 << " lineBuffer size=" << lineBuffer.size();

        if (isShift) {
            selectionEndLine = cursorLine;
            selectionEndColumn = cursorColumn;
        } else {
            selecting = false;
        }

        update();
        return true;
    }

    return false;
}

// 連続空行を1行に圧縮する
static QString collapseBlankLines(const QString& text)
{
    static const QRegularExpression reMultiBlank(R"((\r?\n){2,})");
    QString result = text;
    result.replace(reMultiBlank, QStringLiteral("\n\n"));
    return result;
}

void TextCanvas::handlePaste()
{
    const QClipboard* clipboard = QGuiApplication::clipboard();
    QString text = collapseBlankLines(clipboard->text());

    if (text.isEmpty())
        return;

           // 👇 1. 選択されていれば削除しておく
    if (selecting) {
        deleteSelectedText();  // ← ★ この処理が必要！
        selecting = false;
    }

    insertTextAtCursor(text);
    update();
}

void TextCanvas::pushUndo(const EditAction& action)
{
    undoStack.push_back(action);
    if (undoStack.size() > MAX_UNDO_DEPTH) {
        undoStack.erase(undoStack.begin());  // 古い履歴を削除
    }
    redoStack.clear();  // 新しい操作が入ったらRedoは無効
}

void TextCanvas::handleUndo()
{
    if (undoStack.empty()) {
//        qDebug() << "[Undo] Nothing to undo.";
        return;
    }

    EditAction action = undoStack.back();
    undoStack.pop_back();

//    qDebug() << "[Undo]" << (action.type == EditType::Insert ? "Insert" :
//                                 action.type == EditType::Delete ? "Delete" : "Overwrite")
//             << "line:" << action.line << "col:" << action.column
//             << "text:" << action.text
//             << "extra:" << action.extra;

    if (action.line < 0 || action.line >= lines.size())
        return;

    QStringList parts = action.text.split('\n');

    if (action.type == EditType::Insert) {
        if (action.text.isEmpty()) {
            // 新規行挿入のUndo
            if (action.line >= 0 && action.line < lines.size()) {
                lines.erase(lines.begin() + action.line);
            }
            cursorLine = action.line;
            cursorColumn = 0;
        } else {
            if (parts.size() == 1) {
                    // 単一行挿入のUndo
                    QString& text = lines[action.line].updatedText;
                    if (text.isEmpty())
                    text = getEffectiveLineText(action.line);

                    text.remove(action.column, parts[0].length());
            } else if (parts.size() >= 2) {
                    // 複数行挿入（Enterなど）のUndo
                    int linesToRemove = parts.size() - 1;

                    if (action.line + 1 + linesToRemove <= lines.size()) {
                    lines.erase(lines.begin() + action.line + 1,
                                lines.begin() + action.line + 1 + linesToRemove);
                    }

                    QString& text = lines[action.line].updatedText;
                    if (text.isEmpty())
                    text = getEffectiveLineText(action.line);

                    text = text.left(action.column) + action.extra;
            }
        }

        cursorLine = action.line;
        cursorColumn = action.column;
        loadLinesAroundBinary(scrollOffset);
        update();

    } else if (action.type == EditType::Delete) {
        if (parts.size() == 1) {
                // 単純な1文字や範囲削除のUndo
                QString& text = lines[action.line].updatedText;
                if (text.isEmpty())
                text = getEffectiveLineText(action.line);

                text.insert(action.column, parts[0]);

                cursorLine = action.line;
                cursorColumn = action.column + parts[0].length();
        } else if (parts.size() == 2) {
                // 行結合をUndo：元の2行に戻す
                if (action.line < lines.size())
                lines.erase(lines.begin() + action.line);

                Line firstLine;
                firstLine.type = LineType::Inserted;
                firstLine.updatedText = parts[0];

                Line secondLine;
                secondLine.type = LineType::Inserted;
                secondLine.updatedText = parts[1];

                lines.insert(lines.begin() + action.line, secondLine);
                lines.insert(lines.begin() + action.line, firstLine);

                cursorLine = action.line;
                cursorColumn = parts[0].length();
        } else {
                // 複数行削除のUndo：すべて復元
                lines.erase(lines.begin() + action.line);  // 結合行削除

                for (int i = 0; i < parts.size(); ++i) {
                Line line;
                line.type = LineType::Inserted;
                line.updatedText = parts[i];
                lines.insert(lines.begin() + action.line + i, line);
                }

                cursorLine = action.line;
                cursorColumn = parts[0].length();
        }

        update();

    } else if (action.type == EditType::Overwrite) {
        QString& text = lines[action.line].updatedText;
        if (text.isEmpty())
                text = getEffectiveLineText(action.line);

        for (int i = 0; i < action.text.length(); ++i) {
                if (action.column + i < text.length())
                text[action.column + i] = action.text[i];
        }

        cursorLine = action.line;
        cursorColumn = action.column;
        update();
    }

           // Redo用に逆操作を登録（保持内容そのままで十分）
    EditAction inverse = action;
    redoStack.push_back(inverse);
}

#else

void TextCanvas::keyPressEvent(QKeyEvent* event)
{
//----------------------------------------------
        if (lines.empty() || cursorLine < 0 || cursorLine >= static_cast<int>(lines.size()))
            return;

        // Ctrl + V：貼り付け
        if (event->modifiers() & Qt::ControlModifier ) {
            if ( event->key() == Qt::Key_V ) {
                QString clipText = QGuiApplication::clipboard()->text();
                if (!clipText.isEmpty()) {
                    insertTextAtCursor(clipText);
            }   }
            else if ( event->key() == Qt::Key_Z ) {

            }
            loadLinesAroundBinary(scrollOffset);
            return;
        }
        Line& line = lines[cursorLine];
        QString& currentText = (line.updatedText.isEmpty() ? lineBuffer[cursorLine] : line.updatedText);


        qDebug() << "keyPressEvent:" << event->text() << "isEmpty()" << event->text().isEmpty();
        QString input = event->text();
        if (!input.isEmpty() && input.at(0).unicode() >= 0x20 && input.at(0).unicode() != 0x7F &&
            !event->modifiers().testFlag(Qt::ControlModifier)) {
            if (line.updatedText.isEmpty()) {
                line.updatedText = currentText;
            }
            // 編集状態にする（updatedTextにコピー）
            if (line.updatedText.isEmpty()) {
                line.updatedText = currentText;
            }

            for (QChar c : input) {
                if (insertMode) {
                    line.updatedText.insert(cursorColumn, c);
                } else {
                    if (cursorColumn < line.updatedText.length())
                        line.updatedText[cursorColumn] = c;
                    else
                        line.updatedText.append(c);
                }
                cursorColumn++;
            }

            ensureCursorVisible();
            updateHorizontalScroll();
            update();
            qDebug() << "keyPressEvent exit" << event->text() << "isEmpty()" << event->text().isEmpty();
            return;
        }

        switch (event->key()) {
        case Qt::Key_Backspace:
            if (cursorColumn > 0) {
                if (line.updatedText.isEmpty()) line.updatedText = currentText;
                line.updatedText.remove(cursorColumn - 1, 1);
                cursorColumn--;
                qDebug() << "case Qt::Key_Backspace > 0:" << line.updatedText.toUtf8().toHex();
            } else if (cursorLine > 0) {
                // 前の行と結合
                Line& prev = lines[cursorLine - 1];
                QString& prevText = prev.updatedText.isEmpty() ? lineBuffer[cursorLine - 1] : prev.updatedText;

                if (prev.updatedText.isEmpty()) prev.updatedText = prevText;
                if (line.updatedText.isEmpty()) line.updatedText = currentText;

                prev.updatedText += line.updatedText;
                lines.erase(lines.begin() + cursorLine);
                cursorLine--;
                cursorColumn = prev.updatedText.length();
                qDebug() << "case Qt::Key_Backspace +:" << prev.updatedText.toUtf8().toHex();
            }

            ensureCursorVisible();
            update();
            break;

        case Qt::Key_Delete:
            if (line.updatedText.isEmpty()) line.updatedText = currentText;
            if (cursorColumn < line.updatedText.length()) {
                line.updatedText.remove(cursorColumn, 1);
                qDebug() << "case Qt::Key_Delete :" << line.updatedText.toUtf8().toHex();
            } else if (cursorLine + 1 < static_cast<int>(lines.size())) {
                Line& next = lines[cursorLine + 1];
                QString& nextText = next.updatedText.isEmpty() ? lineBuffer[cursorLine + 1] : next.updatedText;

                if (next.updatedText.isEmpty()) next.updatedText = nextText;
                line.updatedText += next.updatedText;
                lines.erase(lines.begin() + cursorLine + 1);
                qDebug() << "case Qt::Key_Delete else:" << next.updatedText.toUtf8().toHex();
            }
            ensureCursorVisible();
            update();
            break;

        case Qt::Key_Return:
        case Qt::Key_Enter: {
            if (line.updatedText.isEmpty()) line.updatedText = currentText;

            QString before = line.updatedText.left(cursorColumn);
            QString after  = line.updatedText.mid(cursorColumn);
            line.updatedText = before;

            Line newLine;
            newLine.type = LineType::Inserted;
            newLine.updatedText = after;
            lines.insert(lines.begin() + cursorLine + 1, newLine);

            cursorLine++;
            cursorColumn = 0;

            ensureCursorVisible();
            update();
            break;
        }

        case Qt::Key_Insert:
            insertMode = !insertMode;
            update();
            break;

        case Qt::Key_Left:
            if (cursorColumn > 0) {
                --cursorColumn;
            } else if (cursorLine > 0) {
                --cursorLine;
                cursorColumn = lineBuffer[cursorLine].length();
            }
            break;

        case Qt::Key_Right:
            if (cursorColumn < lineBuffer[cursorLine].length()) {
                ++cursorColumn;
            } else if (cursorLine + 1 < lineBuffer.size()) {
                ++cursorLine;
                cursorColumn = 0;
            }
            break;

        case Qt::Key_Up:
            if (cursorLine > 0) {
                --cursorLine;
                cursorColumn = std::min<int>(cursorColumn, getLineLength(cursorLine));
                ensureCursorVisible();
            }
            break;

        case Qt::Key_Down:
            if (cursorLine + 1 < totalLines()) {
                ++cursorLine;
                cursorColumn = std::min<int>(cursorColumn, getLineLength(cursorLine));
                ensureCursorVisible();
            }
            break;

        default:
            QWidget::keyPressEvent(event);
            break;
        }

//----------------------------------------------
#if 0
    switch (event->key()) {
    case Qt::Key_Left:
        if (cursorColumn > 0) {
            --cursorColumn;
        } else if (cursorLine > 0) {
            --cursorLine;
            cursorColumn = lineBuffer[cursorLine].length();
        }
        break;

    case Qt::Key_Right:
        if (cursorColumn < lineBuffer[cursorLine].length()) {
            ++cursorColumn;
        } else if (cursorLine + 1 < lineBuffer.size()) {
            ++cursorLine;
            cursorColumn = 0;
        }
        break;

    case Qt::Key_Up:
        if (cursorLine > 0) {
            --cursorLine;
            cursorColumn = std::min<int>(cursorColumn, getLineLength(cursorLine));
            ensureCursorVisible();
        }
        break;

    case Qt::Key_Down:
        if (cursorLine + 1 < totalLines()) {
            ++cursorLine;
            cursorColumn = std::min<int>(cursorColumn, getLineLength(cursorLine));
            ensureCursorVisible();
        }
        break;

    default:
        QWidget::keyPressEvent(event);
        return;
    }
#endif
    ensureCursorVisible();
    update();
}
#endif

void TextCanvas::wheelEvent(QWheelEvent* event) {
#if 0
    if (event->modifiers() & Qt::ControlModifier) {
        int delta = event->angleDelta().y();
        int step = (delta > 0) ? 1 : -1;

        fontSize = std::clamp(fontSize + step, 6, 72);
        editorFont.setPointSize(fontSize);
        loadLinesAroundBinary(scrollOffset);
        update();
    } else {
        int numSteps = event->angleDelta().y() / 120;
        scrollBy(-numSteps);
    }
#endif
    if (event->modifiers() & Qt::ControlModifier) {
            int steps = event->angleDelta().y() / 120;  // ホイール1段 = 120
            if (steps > 0) {
                for (int i = 0; i < steps; ++i) increaseFontSize();
            } else if (steps < 0) {
                for (int i = 0; i < -steps; ++i) decreaseFontSize();
            }
            event->accept();
    } else if (PlayStateManager::instance().getPlayState() == PlayState::Pause) {
        // Pause中はホイールで再生単位を前後移動
        int steps = event->angleDelta().y() / 120;
        int delta = (steps > 0) ? -1 : 1;   // ホイール上=前の単位
        qDebug() << "[HistoryNav] Wheel Pause, steps=" << steps << "historySize=" << playbackHistory.size() << "idx=" << playbackHistory.currentIndex();
        if (playbackHistory.navigate(delta)) {
            auto e = playbackHistory.current();
            qDebug() << "[HistoryNav] navigate ok, line=" << e.lineNumber << "text=" << e.originalText;
            selectByOriginalText(e.lineNumber, e.originalText, e.rawOriginalText, historySearchOffsetForChunk(e));
        } else {
            qDebug() << "[HistoryNav] navigate failed";
        }
        event->accept();
    } else {
            int numSteps = event->angleDelta().y() / 120;
            scrollBy(-numSteps);
    }
}

void TextCanvas::handleRedo()
{
    if (redoStack.empty()) {
//            qDebug() << "[Redo] Nothing to redo.";
            return;
    }

    EditAction action = redoStack.back();
    redoStack.pop_back();

//    qDebug() << "[Redo]" << (action.type == EditType::Insert ? "Insert" :
//                                 action.type == EditType::Delete ? "Delete" : "Overwrite")
//             << "line:" << action.line << "col:" << action.column
//             << "text:" << action.text
//             << "extra:" << action.extra;

    if (action.line < 0 || action.line > static_cast<int>(lines.size()))
            return;

    QStringList parts = action.text.split('\n');

    if (action.type == EditType::Insert) {
            if (parts.size() == 1) {
                Line& line = lines[action.line];
                if (line.updatedText.isEmpty())
                line.updatedText = getEffectiveLineText(action.line);

                line.updatedText.insert(action.column, parts[0]);
            } else if (parts.size() >= 2) {
                Line& line = lines[action.line];
                if (line.updatedText.isEmpty())
                line.updatedText = getEffectiveLineText(action.line);

                QString before = line.updatedText.left(action.column);
                QString after = action.extra;

                line.updatedText = before + parts[0];

                for (int i = 1; i < parts.size() - 1; ++i) {
                Line mid;
                mid.type = LineType::Inserted;
                mid.updatedText = parts[i];
                lines.insert(lines.begin() + action.line + i, mid);
                }

                Line last;
                last.type = LineType::Inserted;
                last.updatedText = parts.last() + after;
                lines.insert(lines.begin() + action.line + parts.size() - 1, last);
            }

            cursorLine = action.line;
            cursorColumn = parts.last().length();

    } else if (action.type == EditType::Delete) {
            if (parts.size() == 1) {
                Line& line = lines[action.line];
                if (line.updatedText.isEmpty())
                line.updatedText = getEffectiveLineText(action.line);

                line.updatedText.remove(action.column, parts[0].length());
            } else if (parts.size() == 2) {
                if (action.line + 1 >= lines.size()) return;

                QString& base = lines[action.line].updatedText;
                if (base.isEmpty())
                base = getEffectiveLineText(action.line);

                QString next = lines[action.line + 1].updatedText;
                if (next.isEmpty())
                next = getEffectiveLineText(action.line + 1);

                base += next;
                lines.erase(lines.begin() + action.line + 1);
            } else {
                for (int i = 0; i < parts.size() - 1; ++i) {
                if (action.line + 1 < lines.size())
                    lines.erase(lines.begin() + action.line + 1);
                }
                Line& line = lines[action.line];
                line.updatedText = parts[0] + action.extra;
            }

            cursorLine = action.line;
            cursorColumn = action.column;

    } else if (action.type == EditType::Overwrite) {
            Line& line = lines[action.line];
            if (line.updatedText.isEmpty())
                line.updatedText = getEffectiveLineText(action.line);

            for (int i = 0; i < action.text.length(); ++i) {
                if (action.column + i < line.updatedText.length())
                line.updatedText[action.column + i] = action.text[i];
            }

            cursorLine = action.line;
            cursorColumn = action.column + action.text.length();
    }

           // Redo の逆操作を Undo スタックにプッシュ
    EditAction inverse;
    inverse.type   = (action.type == EditType::Insert) ? EditType::Delete :
                       (action.type == EditType::Delete) ? EditType::Insert :
                       EditType::Overwrite;

    inverse.line   = action.line;
    inverse.column = action.column;
    inverse.text   = action.text;
    inverse.extra  = action.extra;

    undoStack.push_back(inverse);

    loadLinesAroundBinary(scrollOffset);
    update();
}

#if 1
void TextCanvas::paintEvent(QPaintEvent* event) {
    QPainter painter(this);
    painter.setFont(editorFont);
    painter.setPen(palette().color(QPalette::Text));

    QFontMetrics metrics(editorFont);
    int lineHeight = metrics.height();
    int y = lineHeight;

    QRect drawArea = rect();
    drawArea.setRight(drawArea.right() - vScroll->width());
    drawArea.setBottom(drawArea.bottom() - hScroll->height());
    painter.fillRect(drawArea, palette().color(QPalette::Base));

//    int maxLines = drawArea.height() / lineHeight;
    int visibleLines = std::ceil(static_cast<double>(drawArea.height()) / lineHeight);
    int x = 10 - hScrollOffset;

    // ★ 再描画対象範囲（カーソル点滅時などは1行分の矩形のみ）に交差しない行はスキップ。
    // update(QRect) で部分再描画が来た場合、以前は全行を1文字ずつ描画し直しておりCPU負荷が大きかった。
    const QRect clipRect = event->rect();

    for (int i = 0; i < visibleLines && scrollOffset + i < lines.size(); ++i) {
            int lineIndex = scrollOffset + i;
            y = lineHeight * (i + 1);  // 行のY座標

            QRect rowRect(0, y - lineHeight, drawArea.width(), lineHeight);
            if (!clipRect.intersects(rowRect)) continue;

            const QString text = getEffectiveLineText(lineIndex);
            const QColor normalColor    = palette().color(QPalette::Text);
            const QColor highlightBg    = palette().color(QPalette::Highlight);
            const QColor highlightText  = palette().color(QPalette::HighlightedText);

            // 行内の選択範囲を求める（無ければ selStart==selEnd==-1）
            int selStart = -1, selEnd = -1;
            if (selecting && text.length() > 0) {
                for (int col = 0; col < text.length(); ++col) {
                    if (isWithinSelection(lineIndex, col)) {
                        if (selStart < 0) selStart = col;
                        selEnd = col + 1;
                    }
                }
            }

            int xPos = x;
            const int baseline = y - lineHeight + metrics.ascent();
            if (selStart < 0) {
                // 選択なし行: 1回で描画
                painter.setPen(normalColor);
                painter.drawText(QPoint(xPos, baseline), text);
            } else {
                // 選択あり行: 前段・選択部・後段の最大3セグメントで描画
                const QString preText  = text.left(selStart);
                const QString selText  = text.mid(selStart, selEnd - selStart);
                const QString postText = text.mid(selEnd);

                if (!preText.isEmpty()) {
                    painter.setPen(normalColor);
                    painter.drawText(QPoint(xPos, baseline), preText);
                    xPos += metrics.horizontalAdvance(preText);
                }
                if (!selText.isEmpty()) {
                    int selWidth = metrics.horizontalAdvance(selText);
                    painter.fillRect(QRect(xPos, y - lineHeight, selWidth, lineHeight), highlightBg);
                    painter.setPen(highlightText);
                    painter.drawText(QPoint(xPos, baseline), selText);
                    xPos += selWidth;
                }
                if (!postText.isEmpty()) {
                    painter.setPen(normalColor);
                    painter.drawText(QPoint(xPos, baseline), postText);
                }
            }
    }

           // カーソル描画
    if (cursorVisible) {
            int visibleIndex = cursorLine - scrollOffset;
//            qDebug() << "[paintEvent] cursorLine =" << cursorLine
//                     << " lines.size() =" << lines.size();
            if (visibleIndex >= 0 && visibleIndex < visibleLines && cursorLine < lines.size()) {
                const QString text = getEffectiveLineText(cursorLine);
                int cx = 10 - hScrollOffset + metrics.horizontalAdvance(text.left(cursorColumn));
                int cy = lineHeight * visibleIndex + metrics.ascent();
                int yTop = cy - metrics.ascent();
                int yBottom = cy + metrics.descent();

                painter.setPen(QPen(Qt::red, 2));
                if (insertMode) {
                painter.drawLine(cx, yTop, cx, yBottom);
                } else {
                int charWidth = metrics.horizontalAdvance("W");
                painter.drawRect(cx, yTop, charWidth, yBottom - yTop);
                }
            }
    }

           // ズームボタン描画
    if (zoomButtonsVisible) {
            QStyleOptionButton zoomInOpt, zoomOutOpt, infoOpt;
            zoomInOpt.rect = zoomInRect();
            zoomOutOpt.rect = zoomOutRect();
            infoOpt.rect = infoButtonRect();
            zoomInOpt.text = "A＋";
            zoomOutOpt.text = "A−";
            zoomInOpt.state = QStyle::State_Enabled;
            zoomOutOpt.state = QStyle::State_Enabled;
            infoOpt.text = tr("情報");
            infoOpt.state = QStyle::State_Enabled;

            painter.setOpacity(0.8);
            style()->drawControl(QStyle::CE_PushButton, &zoomInOpt, &painter, this);
            style()->drawControl(QStyle::CE_PushButton, &zoomOutOpt, &painter, this);
            style()->drawControl(QStyle::CE_PushButton, &infoOpt, &painter, this);
            painter.setOpacity(1.0);
    }
	if (menuButtonVisible) {
		QStyleOptionButton menuOpt;
		menuOpt.rect = menuButtonRect();
		menuOpt.text = "≡"; // 三本線マーク
		menuOpt.state = QStyle::State_Enabled;

		painter.setOpacity(0.8);
		style()->drawControl(QStyle::CE_PushButton, &menuOpt, &painter, this);
		painter.setOpacity(1.0);
	}
}
#else
void TextCanvas::paintEvent(QPaintEvent* event) {
    QPainter painter(this);
    painter.setFont(editorFont);
    painter.setPen(palette().color(QPalette::Text));

    qDebug() << "paintEvent  canvas visible?" << this->isVisible() << " size:" << size();
    QFontMetrics metrics(editorFont);
    int lineHeight = metrics.height();
    int y = lineHeight;

    QRect drawArea = rect();
    drawArea.setRight(drawArea.right() - vScroll->width());
    drawArea.setBottom(drawArea.bottom() - hScroll->height());
    painter.fillRect(drawArea, palette().color(QPalette::Base));

    int maxLines = drawArea.height() / lineHeight;
    for (int i = 0; i < maxLines && i < lineBuffer.size(); ++i) {
        painter.drawText(10 - hScrollOffset, y, lineBuffer[i]);
        y += lineHeight;
    }
}
#endif

QRect TextCanvas::characterRect(int line, int column) const
{
    QFontMetrics metrics(font());
    QString sampleChar = QStringLiteral("あ");
    int charWidth = metrics.horizontalAdvance(sampleChar);
    int charHeight = metrics.height();

    int x = column * charWidth;
    int y = line * charHeight;

    return QRect(x, y, charWidth, charHeight);
}

static bool isAfter(int line1, int col1, int line2, int col2)
{
    return (line1 > line2) || (line1 == line2 && col1 > col2);
}

bool TextCanvas::isWithinSelection(int line, int col) const
{
    if (!selecting) return false;

    int startLine = selectionStartLine;
    int startCol = selectionStartColumn;
    int endLine = selectionEndLine;
    int endCol = selectionEndColumn;

           // 選択範囲の始点と終点を正しい順に揃える
    if (startLine > endLine || (startLine == endLine && startCol > endCol)) {
        std::swap(startLine, endLine);
        std::swap(startCol, endCol);
    }

           // 選択範囲内かどうかを判定
    if (line < startLine || line > endLine) {
        return false;
    }

    if (line == startLine && line == endLine) {
        return col >= startCol && col < endCol;
    } else if (line == startLine) {
        return col >= startCol;
    } else if (line == endLine) {
        return col < endCol;
    } else {
        return true;
    }
}

void TextCanvas::setDarkMode(bool enabled) {
    darkModeEnabled = enabled;
    QPalette p = palette();
    if (enabled) {
        p.setColor(QPalette::Base, QColor("#1e1e1e"));
        p.setColor(QPalette::Text, Qt::white);
    } else {
        p.setColor(QPalette::Base, Qt::white);
        p.setColor(QPalette::Text, Qt::black);
    }
    setPalette(p);
    update();
}

#if 0
void TextCanvas::setLines(const QVector<QString>& lines) {
    lineBuffer = lines;
    update();
}
#endif

#if 1
void TextCanvas::mouseMoveEvent(QMouseEvent* event)
{
    QFontMetrics metrics(editorFont);
    int lineHeight = metrics.height();
    // lineBuffer.size() は表示行数の高さ取得のためだけに使う。
    // 表示最終行の手前（ズームボタン領域）でホバー検出。
    int totalVisibleLines = lineBuffer.size();
    int lastLineTopY = (totalVisibleLines - 2) * lineHeight;

    int mouseY = event->pos().y();

    // ---- ズームボタン表示処理 ----
    if ((mouseY >= lastLineTopY - 10) && (lastLineTopY > 10)) {
        if (!zoomHoverTimer->isActive() && !zoomButtonsVisible) {
            hoveringZoomArea = true;
            zoomButtonsVisible = true;
            zoomHoverTimer->start();
        }
    } else {
        zoomHoverTimer->stop();
        if (zoomButtonsVisible) {
            hoveringZoomArea = false;
            zoomButtonsVisible = false;
            update();
        }
    }
    // --- 上部2行ホバーでメニューボタン表示 ---
    if (mouseY <= lineHeight * 2) {
        if (!menuHoverTimer->isActive() && !menuButtonVisible) {
            hoveringMenuArea = true;
            menuHoverTimer->start();
        }
    } else {
        menuHoverTimer->stop();
        if (menuButtonVisible) {
            hoveringMenuArea = false;
            menuButtonVisible = false;
            update();  // 描画更新
        }
    }

    // ---- マウスドラッグによる選択処理 ----
    if (dragging) {
        int line = scrollOffset + (mouseY / lineHeight);
        line = std::clamp(line, 0, totalLines() - 1);

        int x = event->pos().x();
        int charWidth = metrics.horizontalAdvance("あ");
        int column = std::max(0, (x + hScrollOffset - 10) / charWidth);

        cursorLine = line;
        cursorColumn = column;
        selectionEndLine = line;
        selectionEndColumn = column;
        selecting = true;  //

        ensureCursorVisible();
        update();
    }

    QWidget::mouseMoveEvent(event);
}
#else
void TextCanvas::mouseMoveEvent(QMouseEvent* event) {
    QFontMetrics metrics(editorFont);
    int lineHeight = metrics.height();
    int totalVisibleLines = lineBuffer.size();  // または scrollOffset + 表示行数
    int lastLineTopY = (totalVisibleLines - 2) * lineHeight;  // ← ここが最終行の上端

    int mouseY = event->pos().y();

           // 最終行の上端より下にいるか？
    if ((mouseY >= lastLineTopY - 10) &&
        ( lastLineTopY > 10 )){  // 少し余裕をもって
        if (!zoomHoverTimer->isActive() && !zoomButtonsVisible)
//            zoomHoverTimer->start();
            hoveringZoomArea = true;
            zoomButtonsVisible = true;
            zoomHoverTimer->start();
    } else {
        zoomHoverTimer->stop();
        if (zoomButtonsVisible) {
            hoveringZoomArea = false;
            zoomHoverTimer->stop();
            zoomButtonsVisible = false;
            update();
        }
    }

    QWidget::mouseMoveEvent(event);
#if 0
    if (zoomHoverTimer) {
        QRect zoomButtonArea = QRect(0, height() - 55, width(), 40);
        bool inZoomArea = zoomButtonArea.contains(event->pos());

        if (inZoomArea && !hoveringZoomArea) {
            // 入った瞬間だけ start()
            hoveringZoomArea = true;
            zoomHoverTimer->start();
        } else if (!inZoomArea && hoveringZoomArea) {
            // 外に出た瞬間にキャンセル
            hoveringZoomArea = false;
            zoomHoverTimer->stop();
            zoomButtonsVisible = false;
            update();
        }
    }
    QWidget::mouseMoveEvent(event);
#endif
}
#endif

void TextCanvas::mouseReleaseEvent(QMouseEvent* event)
{
    dragging = false;
    if (selectionStartLine == selectionEndLine &&
        selectionStartColumn == selectionEndColumn) {
        selecting = false;  // 範囲なし → 単クリック
    }
    QWidget::mouseReleaseEvent(event);
}

//void TextCanvas::setText(const QString& text)
//{
//    lineBuffer = text.split('\n').toVector();  // QVector<QString>
//    update();                  // 再描画
//}

// 「最近開いたファイル」「ブックマーク」サブメニューは項目数が多くマウスが素通りしやすいため、
// ホバーしてからサブメニューが開くまでの遅延を標準（既定値約256ms）より長くして誤爆を防ぐ。
// QMenu::setStyle()はウィジェットの所有権を取らないため、使い回せるstaticインスタンスにする。
class SlowSubMenuStyle : public QProxyStyle {
public:
    int styleHint(StyleHint hint, const QStyleOption* option = nullptr,
                  const QWidget* widget = nullptr, QStyleHintReturn* returnData = nullptr) const override {
        if (hint == QStyle::SH_Menu_SubMenuPopupDelay) return 900;  // ms
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};
static SlowSubMenuStyle* slowSubMenuStyle() {
    static SlowSubMenuStyle instance;
    return &instance;
}

// ポップアップメニューの配色を「テキスト背景色 黒」設定（darkModeEnabled）に連動させる。
// 以前は常に暗色固定だったため、ライト設定時でもメニューだけ黒背景のままになっていた。
static QString popupMenuStyleSheet(bool dark) {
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

void TextCanvas::contextMenuEvent(QContextMenuEvent *event)
{	SettingValues& settings = ProfileManager::instance().settings();

    QMenu menu(this);
    menu.setStyleSheet(popupMenuStyleSheet(darkModeEnabled));

           // 選択がクリアされないように selecting を強制保持
    bool wasSelecting = selecting;

    QAction *cutAction = menu.addAction(g_editor_strings.cut);
    QAction *copyAction = menu.addAction(g_editor_strings.copy);
    QAction *pasteAction = menu.addAction(g_editor_strings.paste);
    menu.addSeparator();
    QAction *selectAllAction = menu.addAction(g_editor_strings.selectAll);
    QAction *findAction = menu.addAction(g_editor_strings.searchOnly);
	QAction* analyzeAction = menu.addAction(tr("解析（MeCab/VoiceVox/Juman++）"));
	connect(analyzeAction, &QAction::triggered, this, [this]() {
		QString selected = getSelectedText();
		if (!selected.isEmpty()) {
			emit requestMecabAnalysis(selected);  // 必要に応じて定義
		}
	});
	QAction* nbestAction = menu.addAction(tr("N-best分かち書き"));
	connect(nbestAction, &QAction::triggered, this, [this]() {
		QString selected = getSelectedText();
		if (!selected.isEmpty()) {
			emit requestNBestAnalysis(selected);
		}
	});

#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
    auto act  = menu.addAction(tr("確認ウィジェット"));
    connect(act, &QAction::triggered, this, &TextCanvas::showWakatiCorrection);
#endif

    // Pause中 or 選択中のみ表示（wasSelectingを使うことで右クリックによるselecting=falseを回避）
    auto menuState = PlayStateManager::instance().getPlayState();
    if (wasSelecting || menuState == PlayState::Pause || menuState == PlayState::Stop) {
        menu.addSeparator();
#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
        QAction* regAction = menu.addAction(tr("確認キューに登録 (Ctrl+R)"));
        connect(regAction, &QAction::triggered, this, &TextCanvas::registerCurrentSelectionToConfirmDb);
#endif

        QAction* misreadAction = menu.addAction(tr("誤読レポートに追加 (Ctrl+Ins)"));
        connect(misreadAction, &QAction::triggered, this, &TextCanvas::exportMisreadReport);
    }

	// チェック付きメニュー：モニター休止連動ポーズ
	QAction* pauseAction = menu.addAction(tr("モニター休止連動ポーズ"));
	pauseAction->setCheckable(true);
	pauseAction->setChecked(settings.other.displayOutputOffThenPause);  // ← どこかにこの設定を保持してる場合
	connect(pauseAction, &QAction::toggled, this, [this](bool checked) {
	SettingValues& settings = ProfileManager::instance().settings();
		settings.other.displayOutputOffThenPause = checked;  // 必要に応じて設定を保持
//		emit monitorPauseSettingChanged(checked);  // 必要に応じて定義
	});
	QAction* soundSkipAction = new QAction(tr("音声出力をスキップ"), this);
	soundSkipAction->setCheckable(true);
	soundSkipAction->setChecked(settings.oper.soundOutputSkip);  // 初期状態

	connect(soundSkipAction, &QAction::toggled, this, [=](bool checked) {
	SettingValues& settings = ProfileManager::instance().settings();
		settings.oper.soundOutputSkip = checked;
	});
	menu.addAction(soundSkipAction);

	menu.addSeparator();
    // ジャンプサブメニュー
    QMenu* jumpMenu = menu.addMenu(tr("ジャンプ"));
    QAction* jumpTopAction    = jumpMenu->addAction(tr("先頭へ"));
    QAction* jumpBottomAction = jumpMenu->addAction(tr("末尾へ"));
    QAction* jumpLineAction   = jumpMenu->addAction(tr("指定行へ..."));

	menu.addSeparator();
    // 再生中（Play/Pause）に別ファイルへ切り替わると、再生位置とキャンバス内容が
    // 食い違って「違うファイルを読み込んで真っ黒になった」ような事故につながるため、
    // ファイル切り替え系の操作はStop状態の時のみ有効にする。
    bool canSwitchFile = (menuState == PlayState::Stop);
    QAction* openAction = menu.addAction(tr("ファイルを開く..."));
    openAction->setEnabled(canSwitchFile);
    connect(openAction, &QAction::triggered, this, [this]() {
        this->openFileWithDialog(this);  // 親をthisでOK（QWidget*）
    });
    QAction* webNovelAction = menu.addAction(tr("Web小説取得..."));
    connect(webNovelAction, &QAction::triggered, this, [this]() {
        auto* dlg = new WebNovelFetchDialog(this, this);
        webFetchDialog_ = dlg;
        dlg->show();
    });
    // 🔽 MRUサブメニュー
    QMenu* recentMenu = menu.addMenu(tr("最近開いたファイル"));
    recentMenu->setStyle(slowSubMenuStyle());  // ホバー誤爆防止のため開くまでの遅延を延長
    recentMenu->menuAction()->setEnabled(canSwitchFile);

    // MRU一覧は ProfileManager（iniファイル・machine/checkCode不一致で自動リセット）が
    // 唯一の情報源。以前はレジストリ（QSettings("YourApp","TextEditor")）の別リストを
    // 使っていたが、exeコピー先やマシンをまたいで残留し「新品フォルダなのに前回ファイルの
    // ダイアログが出る」原因になっていたため廃止。
    for (const auto& info : ProfileManager::instance().settings().oper.mruFiles) {
        QAction* recentAction = recentMenu->addAction(info.filePath);
        connect(recentAction, &QAction::triggered, this, [this, info]() {
            if (QFile::exists(info.filePath)) {
                int codePage = detectFileCodePage(info.filePath);
                if (codePage != -1) {
                    setFile(info.filePath, codePage);  // ← ここで cursorLine が復元されるようにしておけばOK
                } else {
                    QMessageBox::warning(this, tr("エラー"), tr("対応していない文字コードです:\n%1").arg(info.filePath));
                }
            } else {
                QMessageBox::warning(this, tr("ファイルが見つかりません"),
                                     tr("次のファイルは存在しません:\n%1").arg(info.filePath));
            }
        });
    }
    // 🔽 ブックマークサブメニュー（MRUとは別枠、同一ファイル複数登録可）
    QMenu* bookmarkMenu = menu.addMenu(tr("ブックマーク"));
    bookmarkMenu->setStyle(slowSubMenuStyle());  // ホバー誤爆防止のため開くまでの遅延を延長
    QAction* addBookmarkAction = bookmarkMenu->addAction(tr("現在行をブックマークに追加"));
    addBookmarkAction->setEnabled(!filePath.isEmpty());
    connect(addBookmarkAction, &QAction::triggered, this, [this]() {
        if (filePath.isEmpty()) return;
        bool ok = false;
        QString label = QInputDialog::getText(this, tr("ブックマークを追加"),
                                              tr("メモ（省略可）:"), QLineEdit::Normal,
                                              QString(), &ok);
        if (!ok) return;
        ProfileManager::instance().addBookmark(filePath, cursorLine, label);
    });

    const auto& bookmarks = settings.oper.bookmarks;
    if (!bookmarks.isEmpty()) {
        bookmarkMenu->addSeparator();
        // 件数が多いとQMenuが画面を埋め尽くし2列表示になり誤クリックの原因になるため、
        // 一覧はスクロール可能な専用ダイアログ（チェックボックスで一括削除も可）に集約する。
        QAction* listBookmarkAction = bookmarkMenu->addAction(tr("ブックマーク一覧...（%1件）").arg(bookmarks.size()));
        connect(listBookmarkAction, &QAction::triggered, this, [this]() {
            showBookmarkListDialog();
        });
    }

    menu.addSeparator();
    // 上書き保存
    menu.addAction(g_editor_strings.save, this, [this]() {
        if (!filePath.isEmpty()) {
            if (safeOverwriteToFile(filePath)) {
                modifiedCount = 0;
            }
        } else {
            saveFileAs();
        }
        updateWindowTitle();  //
    });

           // 名前を付けて保存
    menu.addAction(g_editor_strings.saveAs, this, &TextCanvas::saveFileAs);

    QAction *action = menu.exec(event->globalPos());
    // ポップアップ中に無効化された場合でも復元
    selecting = wasSelecting;
    update();  // 再描画（反転復元）
    if (!action) return;

    if (action == cutAction) {
        copySelectionToClipboard();
        deleteSelectedText();
    } else if (action == copyAction) {
        copySelectionToClipboard();
    } else if (action == pasteAction) {
        pasteFromClipboard();
    } else if (action == selectAllAction) {
        selectAll();
    } else if (action == findAction) {
        showFindDialog();
    } else if (action == jumpTopAction) {
        cursorLine = 0;
        cursorColumn = 0;
        ensureCursorVisible();
        update();
    } else if (action == jumpBottomAction) {
        cursorLine = std::max(0, totalLines() - 1);
        cursorColumn = 0;
        ensureCursorVisible();
        update();
    } else if (action == jumpLineAction) {
        bool ok = false;
        int line = QInputDialog::getInt(this, tr("指定行へジャンプ"),
                                        tr("行番号 (1〜%1):").arg(totalLines()),
                                        cursorLine + 1, 1, totalLines(), 1, &ok);
        if (ok) {
            cursorLine = std::clamp(line - 1, 0, totalLines() - 1);
            cursorColumn = 0;
            ensureCursorVisible();
            update();
        }
    }
}

// --- 以下は仮の補助関数の定義（中身は TextCanvas 側で実装） ---
void TextCanvas::copySelectionToClipboard()
{
    // 選択範囲のテキストを取得してクリップボードへ
    QString selected = getSelectedText();
    QGuiApplication::clipboard()->setText(selected);
}

void TextCanvas::pasteFromClipboard()
{
    QString text = collapseBlankLines(QGuiApplication::clipboard()->text());
    insertTextAtCursor(text);
}

void TextCanvas::selectAll()
{
    if (lines.empty()) return;

    selectionStartLine = 0;
    selectionStartColumn = 0;

    selectionEndLine = lines.size() - 1;

    const int lastLineIndex = lines.size() - 1;
    const QString lastLineText = getEffectiveLineText(lastLineIndex);
    selectionEndColumn = lastLineText.length();

    cursorLine = selectionEndLine;
    cursorColumn = selectionEndColumn;

    selecting = true;
    update();
}

void TextCanvas::deleteSelectedText()
{
    if (!selecting || lines.empty())
        return;

    int startLine = selectionStartLine;
    int startCol  = selectionStartColumn;
    int endLine   = selectionEndLine;
    int endCol    = selectionEndColumn;

           // 選択順序を正規化
    if (startLine > endLine || (startLine == endLine && startCol > endCol)) {
        std::swap(startLine, endLine);
        std::swap(startCol, endCol);
    }

    // 全選択（先頭〜末尾まるごと）の削除かどうかを判定。部分選択の削除は
    // 通常の編集操作として確認不要だが、全選択は読み上げ中の誤操作で
    // 本文が丸ごと消えると事故になるため、読み上げ中のみ確認する。
    const int lastLineIndex = static_cast<int>(lines.size()) - 1;
    const bool isFullSelection = (startLine == 0 && startCol == 0
                                   && endLine == lastLineIndex
                                   && endCol == getEffectiveLineText(lastLineIndex).length());
    if (isFullSelection && PlayStateManager::instance().getPlayState() != PlayState::Stop) {
        QMessageBox::StandardButton reply = QMessageBox::question(
            this,
            tr("全文削除の確認"),
            tr("読み上げ中です。テキストを全て削除しますか？"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (reply != QMessageBox::Yes)
            return;
    }

           // Undoのため、削除対象の文字列を取得・記録
    QString deletedText = getSelectedText();
    EditAction action = {
        EditType::Delete,
        startLine,
        startCol,
        deletedText
    };
    pushUndo(action);

           // 編集対象行の updatedText を初期化（未編集の場合）
    for (int i = startLine; i <= endLine; ++i) {
        if (lines[i].updatedText.isEmpty())
            lines[i].updatedText = getEffectiveLineText(i);
    }

    if (startLine == endLine) {
        // 単一行選択の削除
        QString& text = lines[startLine].updatedText;
        text.remove(startCol, endCol - startCol);
    } else {
        // 複数行選択の削除
        QString& firstLineText = lines[startLine].updatedText;
        QString& lastLineText  = lines[endLine].updatedText;

        QString merged = firstLineText.left(startCol) + lastLineText.mid(endCol);
        lines[startLine].updatedText = merged;

        // 中間行（startLine+1 ～ endLine）を削除
        lines.erase(lines.begin() + startLine + 1, lines.begin() + endLine + 1);
    }

    // updatedText.isEmpty() は Original 行では「未編集なので元ファイルから読む」
    // という番兵にも使われている。そのまま空文字にすると、全文カット後に残した
    // 先頭行が loadLinesAroundBinary() で元ファイルから復活してしまう。
    // 空になった編集済み行は Inserted 扱いにして、空行そのものを保持する。
    if (lines[startLine].updatedText.isEmpty()) {
        lines[startLine].type = LineType::Inserted;
        lines[startLine].originalLineIndex = -1;
        lines[startLine].byteOffset = -1;
        lines[startLine].nextByteOffset = -1;
    }

    cursorLine = startLine;
    cursorColumn = startCol;
    selecting = false;

    loadLinesAroundBinary(scrollOffset);  // 表示更新のため再読み込み
    update();
}



QString TextCanvas::getSelectedText() const
{
    if (!selecting || lines.empty())
        return QString();

    int startLine = selectionStartLine;
    int startCol  = selectionStartColumn;
    int endLine   = selectionEndLine;
    int endCol    = selectionEndColumn;

    if (startLine > endLine || (startLine == endLine && startCol > endCol)) {
        std::swap(startLine, endLine);
        std::swap(startCol, endCol);
    }

    QStringList result;
    for (int line = startLine; line <= endLine; ++line) {
        QString text = getEffectiveLineText(line);

        if (line == startLine && line == endLine) {
            result << text.mid(startCol, endCol - startCol);
        } else if (line == startLine) {
            result << text.mid(startCol);
        } else if (line == endLine) {
            result << text.left(endCol);
        } else {
            result << text;
        }
    }

    return result.join("\n");
}

void TextCanvas::moveCursorToEnd()
{
    cursorLine = std::max(0, totalLines() - 1);
    cursorColumn = getEffectiveLineText(cursorLine).length();
    ensureCursorVisible();
    update();
}

void TextCanvas::appendTextAtEnd(const QString& text)
{
    // 再生中・一時停止中にバックグラウンドで追記（Web小説取得の次話取得等）しても、
    // 現在のカーソル（＝読み上げ位置）が動いて再生が止まってしまわないよう、
    // 追記前後でカーソル位置を退避・復元する
    const int savedLine = cursorLine;
    const int savedColumn = cursorColumn;

    moveCursorToEnd();

    // 見出し行消失バグ対策: insertTextAtCursor()はカーソル位置（＝現在の最終行）に
    // 新規テキストの最初のセグメントを「新しい行」としてではなく既存の最終行
    // オブジェクトへ直接連結する（Line.updatedText = before + insertedLines.first()）。
    // Web小説取得は「タイトル + \n\n + 本文 + \n\n」という形でチャンクを追記するため、
    // 前回追記分の末尾の空行がこの「既存の最終行」になっているケースが多い。
    // 読み上げフィードループ(feedLineIndex)は空行を読み飛ばして通過するだけなので、
    // 次の追記が来るより前にこの空行を既に通過済み（feedLineIndex > mergeLineIndex）
    // だと、そこへ後から連結されたタイトル等のテキストは前方向にしか進まない
    // feedLineIndexに二度と拾われず、丸ごと読み上げられなくなる。
    // 連結先が元々空行だった場合に限り、読み飛ばし済みでも安全にfeedLineIndexを
    // 巻き戻して再度拾えるようにする（空行はまだ何も読み上げていないため巻き戻しても
    // 二重読み上げにはならない）。
    const int mergeLineIndex = std::max(0, totalLines() - 1);
    const bool mergeLineWasEmpty = getEffectiveLineText(mergeLineIndex).trimmed().isEmpty();

    suppressScrollAdjustOnInsert_ = true;
    insertTextAtCursor(text);
    suppressScrollAdjustOnInsert_ = false;

    if (mergeLineWasEmpty && feedLineIndex > mergeLineIndex) {
        feedLineIndex = mergeLineIndex;
    }

    cursorLine = std::clamp(savedLine, 0, std::max(0, totalLines() - 1));
    cursorColumn = std::clamp(savedColumn, 0, static_cast<int>(getEffectiveLineText(cursorLine).length()));
    // ensureCursorVisible()は画面外に出た時だけ最小限スクロールする仕様のため、
    // 追記のたびに読み上げ位置（反転行）が画面端に寄ってガクガク動いて見える。
    // ここでは常に縦中央へ戻すscrollToCursorIfNeeded()を使う。
    scrollToCursorIfNeeded();

    // ensureCursorVisible() 経由の loadLinesAroundBinary() は scrollOffset が
    // 範囲外（例: 追記前は末尾付近で targetLine >= lines.size() だった等）だと
    // 早期returnして vScroll の range 更新をスキップすることがあるため、
    // 追記でドキュメント総行数が変わったことを確実に反映させるためここで明示的に更新する
    int visibleLines = std::max(1, height() / std::max(1, QFontMetrics(editorFont).height()));
    vScroll->blockSignals(true);
    vScroll->setRange(0, std::max(0, totalLines() - 1));
    vScroll->setPageStep(visibleLines);
    vScroll->setValue(scrollOffset);
    vScroll->blockSignals(false);

    // 追記により新しく読める行が増えたことをフィードパイプラインに反映する。
    // MecabParserThreadはmecabQueueが空になるとrequestFeed()を再発行せず
    // ただ10msポーリングで待機するだけの実装のため、ここで明示的に
    // onMecabFeedRequested()を呼ばないと、既に「全文終端」扱い(g_feedExhausted)に
    // なった後に追記された新しい行がいつまでもmecabQueueに供給されない
    // （＝読み上げが再開されない）。
    if (mecabThread && mecabThread->isRunning()) {
        onMecabFeedRequested();
    }

    update();
}

void TextCanvas::insertTextAtCursor(const QString& text)
{
    if (lines.empty()) {
        // 空のキャンバス（未読み込み状態）への挿入は無条件に受け入れる
        // （例: Web小説取得でファイル未読み込みのまま取得開始した場合）
        Line emptyLine;
        emptyLine.type = LineType::Original;
        lines.push_back(emptyLine);
        cursorLine = 0;
        cursorColumn = 0;
    }

    if (cursorLine < 0 || cursorLine >= static_cast<int>(lines.size()))
        return;

           // 現在行のテキストを取得（updatedText があればそれを、なければ originalText など）
    Line& line = lines[cursorLine];
//    const int lastLineIndex = lines.size() - 1;
    const QString effectiveText = getEffectiveLineText(cursorLine);

    QString afterText = effectiveText.mid(cursorColumn);

           // Undo登録
    EditAction action;
    action.type = EditType::Insert;
    action.line = cursorLine;
    action.column = cursorColumn;
    action.text = text;
    action.extra = afterText;
    pushUndo(action);

    QStringList insertedLines = text.split('\n');

           // updatedText をセット（以後この行は更新済み扱い）
    if (line.updatedText.isEmpty()) {
        line.updatedText = effectiveText;
    }

    if (insertedLines.size() == 1) {
        // 単一行の挿入
        line.updatedText.insert(cursorColumn, insertedLines.first());
        cursorColumn += insertedLines.first().length();
    } else {
        // 複数行にまたがるテキストの挿入
        QString before = line.updatedText.left(cursorColumn);
        QString after = line.updatedText.mid(cursorColumn);

               // 最初の行の更新
        line.updatedText = before + insertedLines.first();

               // 中間行の挿入
        int insertPos = cursorLine + 1;
        for (int i = 1; i < insertedLines.size() - 1; ++i) {
            Line newLine;
            newLine.type = LineType::Original;
            newLine.updatedText = insertedLines[i];
            lines.insert(lines.begin() + insertPos, newLine);
            ++insertPos;
        }

               // 最終行の挿入（末尾のテキスト付き）
        Line newLine;
        newLine.type = LineType::Original;
        newLine.updatedText = insertedLines.last() + after;
        lines.insert(lines.begin() + insertPos, newLine);

        cursorLine = insertPos;
        cursorColumn = insertedLines.last().length();
    }

    modifiedCount++;
    loadLinesAroundBinary(scrollOffset);  // 表示バッファ更新（lineBuffer更新あり）
//    update();

           // スクロール調整（appendTextAtEnd()からの一時的な末尾カーソルでは抑制。
           // 理由はsuppressScrollAdjustOnInsert_宣言部のコメント参照）
    if (!suppressScrollAdjustOnInsert_) {
        int visibleLines = height() / fontMetrics().height();
        if (cursorLine < scrollOffset) {
            scrollOffset = cursorLine;
        } else if (cursorLine >= scrollOffset + visibleLines) {
            scrollOffset = cursorLine - visibleLines + 1;
        }
    }

    updateHorizontalScroll();
    updateWindowTitle();  //
    update();
}

#if 0
void TextCanvas::ensureCursorVisible()
{
    qDebug() << "ensureCursorVisible enter cursorLine=" << cursorLine << "scrollOffset=" << scrollOffset;
    int visibleLines = height() / fontMetrics().height();
    if (cursorLine < scrollOffset) {
        scrollOffset = cursorLine;
    } else if (cursorLine >= scrollOffset + visibleLines - 2) {
        scrollOffset = cursorLine - visibleLines + 3;
    }

    // オーバースクロール防止（行バッファを超えない）
    if (scrollOffset > lineBuffer.size() - visibleLines) {
        scrollOffset = lineBuffer.size() - visibleLines;
    }
    if (scrollOffset < 0) {
        scrollOffset = 0;
    }
    // オフセットインデックスが利用可能なら、再読み込み
//    if (offsetIndex && offsetIndex->isReady()) {
//        loadLinesAroundBinary(scrollOffset);
//    }
    update();
    qDebug() << "ensureCursorVisible exit cursorLine=" << cursorLine << "scrollOffset=" << scrollOffset <<"visibleLines = " << visibleLines << "lineBuffer.size()" << lineBuffer.size();
}
#else
void TextCanvas::ensureCursorVisible(bool center) {
    int visibleLines = height() / QFontMetrics(editorFont).height();
    int maxScrollOffset = std::max(0, totalLines() - visibleLines);

    if (center) {
        // ブックマークジャンプ等、目的の行を探しやすくしたい場合は画面上下中央に来るようにする。
        // （端に来る通常挙動だと、一番上/一番下ギリギリに表示されて見落としやすいという指摘への対応）
        if (cursorLine < scrollOffset || cursorLine >= scrollOffset + visibleLines) {
            scrollOffset = std::clamp(cursorLine - visibleLines / 2, 0, maxScrollOffset);
        }
    } else if (cursorLine < scrollOffset) {
        scrollOffset = cursorLine;
    } else if (cursorLine >= scrollOffset + visibleLines - 1) {
        //    } else if (cursorLine >= scrollOffset + visibleLines - 2) {
        scrollOffset = std::min(maxScrollOffset, cursorLine - visibleLines + 1);
        if (scrollOffset < 0)
            scrollOffset = 0;
    }
    qDebug() << "[ensureCursorVisible] current scrollOffset =" << scrollOffset
             << "  new =" << (cursorLine - visibleLines / 2);

    loadLinesAroundBinary(scrollOffset);
    vScroll->blockSignals(true);
    vScroll->setValue(scrollOffset);
    vScroll->blockSignals(false);
    update();
}
#endif

// --- 以下は仮の補助関数の定義（中身は TextCanvas 側で実装） ---
#if 0
void TextCanvas::copySelectionToClipboard()
{
    QString selected = getSelectedText();
    QGuiApplication::clipboard()->setText(selected);
}

void TextCanvas::pasteFromClipboard()
{
    QString text = collapseBlankLines(QGuiApplication::clipboard()->text());
    insertTextAtCursor(text);
}

void TextCanvas::selectAll()
{
    // 全行を選択する仮の処理
    selectionStart = {0, 0};
    selectionEnd = {lineBuffer.size() - 1, lineBuffer.last().length()};
    update();
}

void TextCanvas::deleteSelectedText()
{
  // 選択範囲を削除する処理をここに記述
}

QString TextCanvas::getSelectedText() const
{
    return QString(); // 実際の選択範囲からテキストを抽出
}
#endif



// --- 以下は TextCanvas に追加するポップアップメニュー処理例 ---
bool TextCanvas::hasSelection() const
{
    // 仮の選択判定（開始位置と終了位置が異なるなら選択あり）
    return selectionStart != selectionEnd;
}

void TextCanvas::replaceSelectionWithText(const QString& text)
{
    // 仮：選択範囲の削除と挿入処理
    deleteSelectedText();
    insertTextAtCursor(text);
    update();
}

#if 0
void TextCanvas::buildLinesFromFileAsync()
{
    const QString path = filePath;
    const int codePage = fileCodePage;

    QtConcurrent::run([this, path, codePage]() {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;

        QByteArray raw = file.readAll();
        QString text;

        switch (codePage) {
        case 65001:
            text = QString::fromUtf8(raw);
            break;
        case 932:
            text = QString::fromLocal8Bit(raw);
            break;
        case 1200:
            text = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), raw.size() / 2);
            break;
        case 1201:
            text = QStringDecoder(QStringDecoder::Utf16BE).decode(raw);
            break;
        default:
            text = QString::fromUtf8(raw);
            break;
        }

        LineEnding detectedEnding = LineEnding::LF;
        if (raw.contains("\r\n")) detectedEnding = LineEnding::CRLF;
        else if (raw.contains("\r")) detectedEnding = LineEnding::CR;

        QStringList splitLines = text.split(QRegularExpression("[\r\n]+"), Qt::KeepEmptyParts);
        std::deque<Line> parsedLines;
        qint64 offset = 0;
        for (const QString& lineStr : splitLines) {
            QByteArray encoded;
            switch (codePage) {
            case 65001: encoded = lineStr.toUtf8(); break;
            case 932:   encoded = lineStr.toLocal8Bit(); break;
            case 1200:  encoded = QByteArray(reinterpret_cast<const char*>(lineStr.utf16()), lineStr.size() * 2); break;
            default:    encoded = lineStr.toUtf8(); break;
            }

            Line line;
            line.type = LineType::Original;
            line.originalLineIndex = static_cast<int>(parsedLines.size());
            line.byteOffset = offset;
            line.nextByteOffset = offset + encoded.size();
            line.updatedText.clear();

            parsedLines.push_back(std::move(line));
            offset = line.nextByteOffset;
        }

        QMetaObject::invokeMethod(this, [this, parsedLines = std::move(parsedLines), detectedEnding]() mutable {
                lines = std::move(parsedLines);
                fileLineEnding = detectedEnding;
                scrollOffset = 0;
                cursorLine = 0;
                cursorColumn = 0;
                update();
            }, Qt::QueuedConnection);
    });
}
#endif


QString TextCanvas::readTextLineRaw(qint64 offset, qint64 nextOffset) const
{
    if (offset < 0 || nextOffset <= offset || filePath.isEmpty())
        return QString();

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return QString();

    qint64 length = nextOffset - offset;
    file.seek(offset);
    QByteArray raw = file.read(length);

    QString decoded;
    switch (fileCodePage) {
    case 65001:
        decoded = QString::fromUtf8(raw);
        break;
    case 932:
        decoded = QString::fromLocal8Bit(raw);
        break;
    case 1200:
        decoded = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), raw.size() / 2);
        break;
    case 1201:
        decoded = QStringDecoder(QStringDecoder::Utf16BE).decode(raw);
        break;
    default:
        decoded = QString::fromUtf8(raw);  // fallback
        break;
    }

    return decoded.trimmed();  // 改行除去（用途によっては必要）
}

QString TextCanvas::getEffectiveLineText(int lineIndex) const
{
    if (lineIndex < 0 || lineIndex >= lines.size()) return QString();

    const Line& line = lines[lineIndex];
    if (!line.updatedText.isEmpty()) {
        return line.updatedText;
    }
    return readTextLineRaw(line.byteOffset, line.nextByteOffset);
}

void TextCanvas::loadLinesAroundBinary(int targetLine)
{
    lineBuffer.clear();
//    qDebug() << "[loadLinesAroundBinary entry]"
//             << "targetLine=" << targetLine
//             << "lines.size()=" << lines.size();

    if (lines.empty() || targetLine < 0 || targetLine >= static_cast<int>(lines.size()))
        return;

//    int visibleLines = height() / QFontMetrics(editorFont).height();
    int visibleLines = std::ceil(static_cast<double>(height()) / QFontMetrics(editorFont).height());
    int linesToRead = visibleLines + 1;
//    int linesToRead = height() / QFontMetrics(editorFont).height() + 1;
//    int startLine = std::max(0, targetLine - linesToRead / 2);
//    int endLine = std::min(static_cast<int>(lines.size()), startLine + linesToRead);
//	scrollOffset = std::max(0, std::min(targetLine - visibleLines / 2,
//							static_cast<int>(lines.size()) - visibleLines));
    int startLine = scrollOffset;
    int endLine = std::min(totalLines(), startLine + linesToRead);

//    qDebug() << "loadLinesAroundBinary startLine=" << startLine
//             << "endLine=" << endLine
//             << "totalLines=" << lines.size();
//    qDebug() << "[loadLinesAroundBinary] scrollOffset =" << scrollOffset
//             << "linesToRead =" << linesToRead
//             << "startLine =" << startLine << "endLine =" << endLine;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;

    for (int i = startLine; i < endLine; ++i) {
        const Line& line = lines[i];

//        qDebug() << "Rendering line" << i
//                 << "offset=" << line.byteOffset
//                 << "nextOffset=" << line.nextByteOffset
//                 << "updatedText.isEmpty=" << line.updatedText.isEmpty()
//                 << "type=" << static_cast<int>(line.type);

        if (!line.updatedText.isEmpty()) {
            // 編集された行（Original, Modified, Insertedを問わず）
            lineBuffer.append(line.updatedText);
        } else if (line.type == LineType::Inserted) {
            // 挿入された新規行で updatedText が空（空行）
//            qDebug() << "Line" << i << "has invalid offset or edited line.";
            lineBuffer.append("");
        } else if (line.byteOffset >= 0 && line.nextByteOffset > line.byteOffset) {
            QString decoded =
                readTextLineRaw( line.byteOffset, line.nextByteOffset);
#if 0
            qint64 length = line.nextByteOffset - line.byteOffset;
            file.seek(line.byteOffset);
            QByteArray raw = file.read(length);

            switch (fileCodePage) {
            case 65001:
                decoded = QString::fromUtf8(raw);
                break;
            case 932:
                decoded = QString::fromLocal8Bit(raw);
                break;
            case 1200:
                decoded = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), raw.size() / 2);
                break;
            case 1201:
                decoded = QStringDecoder(QStringDecoder::Utf16BE).decode(raw);
                break;
            default:
                decoded = QString::fromUtf8(raw);
                break;
            }
            qDebug() << "decoded:" << decoded;
            qDebug() << "raw:" << raw.toHex().left(64);
            qDebug() << "Line" << i << "decoded OK:" << decoded.left(30);

#endif
            lineBuffer.append(decoded.trimmed());
        } else {
            // 無効な行（何もできないので空）
            lineBuffer.append("");
        }
    }
    while (lineBuffer.size() < visibleLines)
        lineBuffer.append("");  // ← これも入れてあれば万全

    QFontMetrics metrics(editorFont);
    int maxWidth = 0;
    for (const QString& line : lineBuffer) {
        maxWidth = std::max(maxWidth, metrics.horizontalAdvance(line));
    }

    int visibleWidth = std::max(1, width() - vScroll->sizeHint().width());
    hScroll->setRange(0, std::max(0, maxWidth - visibleWidth));
    hScroll->setPageStep(visibleWidth);
    if (std::max(0, maxWidth - visibleWidth) > 3) {
        hScroll->setMinimumHeight(16);
        hScroll->setMaximumHeight(16);
        hScroll->show();
    } else {
        hScroll->hide();
        hScroll->setMinimumHeight(0);
        hScroll->setMaximumHeight(0);
        hScrollOffset = 0;
    }
//    qDebug() << "hScroll->setRange(0, " << maxWidth  << " - " << visibleWidth;
//    int visibleLines = height() / QFontMetrics(editorFont).height();
//    vScroll->setRange(0, std::max(0, static_cast<int>(lines.size()) - visibleLines));
    vScroll->setRange(0, std::max(0, static_cast<int>(lines.size()) - 1 ));
    vScroll->setPageStep(visibleLines);
}

void TextCanvas::onOffsetsReady()
{
    if (!offsetIndex || !offsetIndex->isReady()) return;

    const int total = offsetIndex->totalLines();
    lines.clear();
//    lines.reserve(total);

    for (int i = 0; i < total; ++i) {
        qint64 start = offsetIndex->getOffset(i);
        qint64 end = (i + 1 < total) ? offsetIndex->getOffset(i + 1) : fileSize;

        Line line;
        line.type = LineType::Original;
        line.originalLineIndex = i;
        line.byteOffset = start;
        line.nextByteOffset = end;
        line.updatedText.clear();
        lines.push_back(std::move(line));
    }
           // offsetIndexはもう不要 → 解放してメモリ削減
    delete offsetIndex;
    offsetIndex = nullptr;

    update(); // 再描画
}

QString TextCanvas::getLine(int lineIndex) {
    if (lineIndex < 0 || lineIndex >= lines.size()) return QString();

    const Line& line = lines[lineIndex];

    if (!line.updatedText.isEmpty()) {
        return line.updatedText;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return QString();

    qint64 length = line.nextByteOffset - line.byteOffset;
    if (length <= 0) return QString();

    file.seek(line.byteOffset);
    QByteArray raw = file.read(length);
    QString decoded;

    switch (fileCodePage) {
    case 65001: decoded = QString::fromUtf8(raw); break;
    case 932:   decoded = QString::fromLocal8Bit(raw); break;
    case 1200:  decoded = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), raw.size() / 2); break;
    case 1201:  decoded = QStringDecoder(QStringDecoder::Utf16BE).decode(raw); break;
    default:    decoded = QString::fromUtf8(raw); break;
    }

    return decoded;
}

int TextCanvas::getLineLength(int lineIndex) {
    return getLine(lineIndex).length();
}

#include <QMouseEvent>

void TextCanvas::mousePressEvent(QMouseEvent* event) {
    if (menuButtonVisible && menuButtonRect().contains(event->pos())) {
        showMenuPopup(); // メニューを開く処理（任意で定義）
        return;
    }
    if (event->button() == Qt::RightButton) {
        // 右クリックでは選択範囲を維持（MeCabや検索のため）
        return;
    }
    int y = event->pos().y();
    int lineHeight = QFontMetrics(editorFont).height();
    int clickedLine = scrollOffset + (y / lineHeight);
    qDebug() << "[HistoryNav] mousePressEvent: y=" << y << " lineHeight=" << lineHeight
              << " scrollOffset=" << scrollOffset << " -> clickedLine=" << clickedLine
              << " lineText=" << (clickedLine >= 0 && clickedLine < totalLines() ? getEffectiveLineText(clickedLine) : QString("<out of range>"));

    if (clickedLine >= 0 && clickedLine < totalLines()) {
        atPausedPosition_ = false;
        cursorLine = clickedLine;

               // x座標から列を推定（仮実装。実際は文字単位で補正するならここを調整）
        int x = event->pos().x();
        int charWidth = QFontMetrics(editorFont).horizontalAdvance("あ"); // 全角基準
        cursorColumn = std::max(0, (x + hScrollOffset - 10) / charWidth);

        // Pause中は誤読語彙などをクリックするだけで、その語が属する読み上げ単位
        // (文)を反転表示できるようにする（上下キーの履歴ナビと同じ仕組み）。
        // ヒット判定には文字単位で厳密なpositionToColumn()を使う（cursorColumn自体は
        // 既存のドラッグ選択と挙動を揃えるため、上の粗い固定幅計算のままにする）。
        bool jumpedToHistoryEntry = false;
        if (PlayStateManager::instance().getPlayState() == PlayState::Pause) {
            int preciseColumn = positionToColumn(clickedLine, x);
            jumpedToHistoryEntry = selectHistoryEntryAtClick(clickedLine, preciseColumn);
        }

        if (!jumpedToHistoryEntry) {
               // ここが重要！
            dragging = true;
            selecting = false;  // 一旦キャンセルして新規選択
            selectionStartLine = cursorLine;
            selectionStartColumn = cursorColumn;
            selectionEndLine = cursorLine;
            selectionEndColumn = cursorColumn;
        }
        ensureCursorVisible();
        update();
    }
    if (zoomButtonsVisible) {
        if (infoButtonRect().contains(event->pos())) {
            auto* mw = qobject_cast<MainWindow*>(window());
            InfoWindow* iw = mw ? mw->getInfoWindow() : nullptr;
            if (iw) {
                if (iw->isMinimized())
                    iw->showNormal();
                else
                    iw->show();
                iw->raise();
                iw->activateWindow();
            }
            return;
        } else if (zoomInRect().contains(event->pos())) {
            increaseFontSize();
            return;
        } else if (zoomOutRect().contains(event->pos())) {
            decreaseFontSize();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}



void TextCanvas::updateHorizontalScroll()
{
    QFontMetrics metrics(editorFont);
    int maxWidth = 0;
    for (const QString& line : lineBuffer) {
        maxWidth = std::max(maxWidth, metrics.horizontalAdvance(line));
    }

    int visibleWidth = std::max(1, width() - vScroll->sizeHint().width());
    int scrollMax = std::max(0, maxWidth - visibleWidth);

    hScroll->setRange(0, scrollMax);
    hScroll->setPageStep(visibleWidth);

    bool shouldShow = (scrollMax > 0);
    bool isCurrentlyVisible = hScroll->isVisible();

    if (shouldShow != isCurrentlyVisible) {
        if (shouldShow) {
            hScroll->setMinimumHeight(16); // 一般的なスクロールバーの高さ
            hScroll->setMaximumHeight(16);
            hScroll->show();
        } else {
            hScroll->hide();
            hScroll->setMinimumHeight(0);
            hScroll->setMaximumHeight(0);
            hScrollOffset = 0;
        }
    }

           // 👇 resizeEvent が確実に呼ばれるようにズラす
    QMetaObject::invokeMethod(this, [this]() {
            QSize sz = this->size();
            this->resize(sz.width(), sz.height() + 1);
            this->resize(sz);
        }, Qt::QueuedConnection);
//               // 👇 ここが重要：スクロールバー表示状態に応じて再レイアウト
//        QMetaObject::invokeMethod(this, "resize", Qt::QueuedConnection);
//        // または：this->resizeEvent(new QResizeEvent(...)) でもいいが↑の方が安全

//    qDebug() << "updateHorizontalScroll():"
//             << "maxWidth=" << maxWidth
//             << "visibleWidth=" << visibleWidth
//             << "scrollMax=" << scrollMax
//             << "shouldShow=" << shouldShow
//             << "isVisible=" << isCurrentlyVisible;
}

void TextCanvas::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls() || event->mimeData()->hasText()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void TextCanvas::dragMoveEvent(QDragMoveEvent* event)
{
    if (event->mimeData()->hasUrls() || event->mimeData()->hasText()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void TextCanvas::updateMruLine()
{
	if (!filePath.isEmpty()) {
		ProfileManager::instance().updateMruLineForCurrent(filePath, cursorLine);
	}
}

void TextCanvas::dropEvent(QDropEvent* event)
{
    const QMimeData* mime = event->mimeData();

    if (mime->hasUrls()) {
        QList<QUrl> urls = mime->urls();
        if (!urls.isEmpty()) {
            // 読み上げ中にファイルをドロップすると現在の内容が無警告で
            // 置き換わってしまう（メニューの「ファイルを開く」は再生中グレー
            // アウトされるが、ドロップ経路には同じ保護がなかった）ため確認する。
            if (PlayStateManager::instance().getPlayState() != PlayState::Stop) {
                QMessageBox::StandardButton reply = QMessageBox::question(
                    this,
                    tr("ファイル読み込みの確認"),
                    tr("読み上げ中です。ファイルを読み込んで現在の内容を置き換えますか？"),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (reply != QMessageBox::Yes) {
                    event->ignore();
                    return;
                }
            }
            QString newfilePath = urls.first().toLocalFile();

            // PDF ドロップ: txt に変換してから読み込む
            if (newfilePath.toLower().endsWith(".pdf")) {
                QApplication::setOverrideCursor(Qt::WaitCursor);
                QString txtPath = newfilePath;
                txtPath.replace(QRegularExpression(R"(\.pdf$)", QRegularExpression::CaseInsensitiveOption), ".txt");
                wchar_t wszPdf[MAX_PATH * 2] = {};
                wchar_t wszTxt[MAX_PATH * 2] = {};
                newfilePath.toWCharArray(wszPdf);
                txtPath.toWCharArray(wszTxt);
                bool converted = Pdf2Txt(wszPdf, wszTxt);
                if ( !converted )
                {   // ヒナプロ形式でない: 一般PDF処理（未実装）
                    converted = Pdf2TxtGeneral(wszPdf, wszTxt);
                }
                QApplication::restoreOverrideCursor();
                if ( !converted )
                {   QMessageBox::warning(this, tr("PDF変換失敗"),
                                         tr("このPDFは対応していない形式です。"));
                    return;
                }
                newfilePath = txtPath;
            }

            int codepage = detectFileCodePage(newfilePath);
            if (codepage == -1) {
                QMessageBox::warning(this, tr("読み込み失敗"),
                                     tr("このファイルは対応していない文字コード形式です。"));
                return;
            }
			updateMruLine();
            setFile(newfilePath, codepage);
            event->acceptProposedAction();
            updateWindowTitle(true);
            modifiedCount = 0;
            return;
        }
    }

    if (mime->hasText()) {
        QString text = mime->text();
        insertTextAtCursor(text);
        updateHorizontalScroll();
        ensureCursorVisible();
        event->acceptProposedAction();
    }
}

void TextCanvas::increaseFontSize()
{
    editorFont.setPointSizeF(editorFont.pointSizeF() + 1);
	int &fontSize = ProfileManager::instance().settings().oper.editorFontSize;
	fontSize = editorFont.pointSizeF();
    update();
}

void TextCanvas::decreaseFontSize()
{
    editorFont.setPointSizeF(editorFont.pointSizeF() - 1);
    // フォントサイズが変わったため、行数や表示範囲の再計算が必要
    QFontMetrics metrics(editorFont);
    lineHeight = metrics.lineSpacing();
	int &fontSize = ProfileManager::instance().settings().oper.editorFontSize;
	fontSize = editorFont.pointSizeF();

           // 表示バッファとスクロール範囲を更新（仮想関数として）
    loadLinesAroundBinary(scrollOffset);
//    updateVerticalScroll();
    update();
}

void TextCanvas::activateZoomButtons()
{
    zoomButtonsVisible = true;
    QFontMetrics metrics(editorFont);
    lineHeight = metrics.lineSpacing();

           // 表示バッファとスクロール範囲を更新（仮想関数として）
    loadLinesAroundBinary(scrollOffset);
//    updateVerticalScroll();
    update();
}

int TextCanvas::positionToColumn(int line, int x)
{
    if (line < 0 || line >= lines.size()) return 0;

    QString text = getEffectiveLineText(line);

    QFontMetrics metrics(editorFont);
    int col = 0;
    int px = 10 - hScrollOffset;  // 横スクロール対応

    while (col < text.length()) {
        int w = metrics.horizontalAdvance(text[col]);
        if (px + w / 2 >= x) break;
        px += w;
        ++col;
    }

    return col;
}

bool TextCanvas::focusNextPrevChild(bool next)
{
    return false;  // ← これで TAB / Shift+TAB のフォーカス移動を無効化
}

void TextCanvas::showFindDialog() {
    if (!findDialog) {
        findDialog = new FindReplaceDialog(this);
        connect(findDialog, &FindReplaceDialog::searchRequested,
                this, &TextCanvas::findNext);
        connect(findDialog, &FindReplaceDialog::replaceRequested,
                this, &TextCanvas::replaceCurrent);
        connect(findDialog, &FindReplaceDialog::replaceAllRequested,
                this, &TextCanvas::handleReplaceAll);
    }

    QString selected = getSelectedText();
    if (!selected.isEmpty()) {
        findDialog->setSearchText(selected);
    }

    if (!findDialog->isVisible()) {
        int lineHeight = fontMetrics().height();
        int visibleLines = height() / lineHeight;
        int relativeLine = cursorLine - scrollOffset;
        if (relativeLine < 0) relativeLine = 0;
        if (relativeLine >= visibleLines) relativeLine = visibleLines - 1;

        QPoint globalTopLeft = this->mapToGlobal(QPoint(0, 0));

               // X: エディタ右上に寄せる（文章の重なりを避ける）
        int dx = width() - findDialog->width() - 30;
        if (dx < 0) dx = 20;

               // Y: カーソル位置が上半分なら下側へ、下半分なら上側へ
        int dy = (relativeLine < visibleLines / 2)
                     ? height() - findDialog->height() - 40
                     : 40;

        findDialog->move(globalTopLeft + QPoint(dx, dy));
    }

    findDialog->show();
    findDialog->raise();
    findDialog->activateWindow();

           // フォーカスをエディタに戻して青反転維持
    QTimer::singleShot(0, this, [this]() {
        this->activateWindow();
        this->setFocus();
    });
}

void TextCanvas::findNext(const QString& searchText0, bool forward) {
    QString searchText = parseEscapes(searchText0);
    if (searchText.isEmpty()) return;

    if (searchText.isEmpty()) return;
    int startLine = cursorLine;
    int total = totalLines();

    if (forward) {
        for (int i = startLine; i < total; ++i) {
            QString lineText = getEffectiveLineText(i);
            int col = (i == startLine) ? cursorColumn + 1 : 0;
            int pos = lineText.indexOf(searchText, col);
            if (pos >= 0) {
                cursorLine = i;
                cursorColumn = pos;

                selectionStartLine = i;
                selectionStartColumn = pos;
                selectionEndLine = i;
                selectionEndColumn = pos + searchText.length();

                scrollToCursorIfNeeded();
                update();
                // 🔽 フォーカスを強制的に戻す
                this->activateWindow();
                this->setFocus();
                return;
            }
        }
    } else {
        for (int i = startLine; i >= 0; --i) {
            // 開始行かつカーソルが行頭(column 0)の場合、col=-1となり
            // QString::lastIndexOfが「行末から検索」という特別扱いをして
            // 同じ行頭の一致を再ヒットしてしまう(そこから上に検索できなくなるバグ)。
            // その行より前を検索する意味は無いので、開始行自体をスキップする。
            if (i == startLine && cursorColumn <= 0) continue;
            QString lineText = getEffectiveLineText(i);
            int col = (i == startLine) ? cursorColumn - 1 : lineText.length();
            int pos = lineText.lastIndexOf(searchText, col);
            if (pos >= 0) {
                cursorLine = i;
                cursorColumn = pos;

                selectionStartLine = i;
                selectionStartColumn = pos;
                selectionEndLine = i;
                selectionEndColumn = pos + searchText.length();

                scrollToCursorIfNeeded();
                update();
                // 🔽 フォーカスを強制的に戻す
                this->activateWindow();
                this->setFocus();
                return;
            }
        }
    }

    QMessageBox::information(this, tr("検索結果"), tr("見つかりませんでした。"));
}

void TextCanvas::replaceCurrent(const QString& replacement0) {
    QString lineText = getEffectiveLineText(cursorLine);
//    QString searchText = findDialog->searchText();  // 検索語を取得
    QString searchText = parseEscapes(findDialog->searchText());
    if (searchText.isEmpty()) return;
    QString replacement = parseEscapes(replacement0);

    if (lineText.mid(cursorColumn, searchText.length()) == searchText) {
        Line& line = lines[cursorLine];
        if (line.updatedText.isEmpty())
            line.updatedText = getEffectiveLineText(cursorLine);

        line.updatedText.replace(cursorColumn, searchText.length(), replacement);
        cursorColumn += replacement.length();
        findNext( searchText, true ); // 次の一致部分へ移動

//        scrollToCursorIfNeeded();
//        update();
    }
}

void TextCanvas::replaceAll(const QString& searchText0,
                            const QString& replacement0,
                            QWidget* dialogWindow) // ← ダイアログポインタ追加
{
    QString searchText = parseEscapes(searchText0);
    if (searchText.isEmpty()) return;
    QString replacement = parseEscapes(replacement0);

    int count = 0;
    for (int i = 0; i < totalLines(); ++i) {
        QString lineText = getEffectiveLineText(i);
        if (lineText.contains(searchText)) {
            Line& line = lines[i];
            if (line.updatedText.isEmpty())
                line.updatedText = lineText;

            int n = line.updatedText.count(searchText);
            line.updatedText.replace(searchText, replacement);
            count += n;
        }
    }
    // 件数をタイトルバーに反映（"検索と置換 - 12 件置換しました" のように）
    if (dialogWindow) {
        QString title = g_editor_strings.findReplace + g_editor_strings.replaceResult(count);
        dialogWindow->setWindowTitle(title);
    }
/*
    setWindowTitle(STR.findReplace + STR.replaceResult(12));
    QString baseTitle = GlobalStrings.findReplace;  // 例: "検索と置換"
    QString titleWithCount = baseTitle + GlobalStrings.replaceResult(count);
    QWidget* topWindow = window();  // QDialog や QMainWindow など
    if (topWindow) {
        topWindow->setWindowTitle(titleWithCount);
    }
*/
//    QMessageBox::information(this, tr("置換結果"),
//                             tr("%1 箇所を置換しました。").arg(count));
    update();
}

#undef max

void TextCanvas::scrollToCursorIfNeeded() {
//    int visibleLines = height() / fontMetrics().height();
	int visibleLines = std::ceil(static_cast<double>(height()) / fontMetrics().height());

           // カーソル行を中央に表示
    scrollOffset = cursorLine - visibleLines / 2;
    if (scrollOffset < 0) scrollOffset = 0;
	else if (scrollOffset > lines.size() - visibleLines)
		scrollOffset = static_cast<int>(lines.size()) - visibleLines;
    loadLinesAroundBinary(scrollOffset);
    vScroll->blockSignals(true);
    vScroll->setValue(scrollOffset);
    vScroll->blockSignals(false);

           // 横スクロール補正（検索語が右側に隠れないように）
    QString lineText = getEffectiveLineText(cursorLine);
    QFontMetrics metrics(editorFont);
    int cursorX = metrics.horizontalAdvance(lineText.left(cursorColumn));
    int viewportWidth = width();

    if (cursorX < hScroll->value()) {
        hScroll->setValue(cursorX);
    } else if (cursorX > hScroll->value() + viewportWidth - 40) {
        hScroll->setValue(cursorX - viewportWidth + 40);
    }

    update();
}

// textcanvas.cpp
void TextCanvas::handleReplaceAll(const QString& searchText, const QString& replacement) {
    replaceAll(searchText, replacement, qobject_cast<QWidget*>(sender()));
}

QString parseEscapes(const QString& text) {
    QString result = text;

           // 基本的なエスケープシーケンス
    result.replace("\\\\", "\\");  // ← 最初にやる
    result.replace("\\n", "\n");
    result.replace("\\r", "\r");
    result.replace("\\t", "\t");

           // \uXXXX → Unicode 文字 に変換（正規表現使用）
    static QRegularExpression re(R"(\\u([0-9a-fA-F]{4}))");

    QRegularExpressionMatch match;
    int offset = 0;
    while ((offset = result.indexOf(re, offset, &match)) != -1) {
        bool ok = false;
        ushort code = match.captured(1).toUShort(&ok, 16);
        if (ok) {
            result.replace(offset, match.capturedLength(), QChar(code));
            offset += 1;  // 置換後の位置へ進む
        } else {
            offset += match.capturedLength();  // エラー時はスキップ
        }
    }

    return result;
}

bool TextCanvas::safeOverwriteToFile(const QString& path)
{
    QString tempPath = path + ".tmp";

           // ①一時ファイルを開く
    QFile tempFile(tempPath);
    if (!tempFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("保存失敗"),
                             tr("一時ファイルを作成できませんでした。\n%1").arg(tempPath));
        return false;
    }

           // ②エンコード設定
    QTextStream out(&tempFile);
    QStringConverter::Encoding encoding = encodingFromCodePage(fileCodePage);

           // ③書き出し
    for (int i = 0; i < lines.size(); ++i) {
        QString line = getEffectiveLineText(i) + "\n";
        QByteArray encoded = QStringEncoder(encoding)(line);
        out << encoded;
    }

    out.flush();
    tempFile.close();

    if (tempFile.error() != QFile::NoError) {
        QMessageBox::warning(this, tr("保存失敗"),
                             tr("一時ファイルの書き込み中にエラーが発生しました。\n%1").arg(tempPath));
        tempFile.remove();
        return false;
    }

           // ④元ファイル削除を試みる
    if (QFile::exists(path) && !QFile::remove(path)) {
        QMessageBox::warning(this, tr("保存失敗"),
                             tr("元ファイルを削除できませんでした。\n以下のテンポラリファイルに保存されています：\n%1").arg(tempPath));
        return false;
    }

           // ⑤テンポラリ→元ファイルにリネーム
    if (!QFile::rename(tempPath, path)) {
        QMessageBox::warning(this, tr("保存失敗"),
                             tr("保存ファイルを確定できませんでした。\n以下のテンポラリファイルを手動で確認してください：\n%1").arg(tempPath));
        return false;
    }
    updateWindowTitle(true);  // ← 保存成功後
    modifiedCount = 0;

    return true;
}

void TextCanvas::saveFileAs()
{
    QString path = QFileDialog::getSaveFileName(this,
                tr("名前を付けて保存"),
                QString(),
                tr("テキストファイル (*.txt);;すべてのファイル (*)"));
    if (path.isEmpty())
        return;

    if (safeOverwriteToFile(path)) {
        filePath = path;
        switch (fileCodePage) {
        case 1200:
        case 1201:
        case 932:           // Shift-JIS（Windowsのみ）
            break;
        default:            // fallback
            fileCodePage = 65001;
        }
//        updateWindowTitle(true);  // ← 保存成功後
//        modifiedCount = 0;
    }
}

QStringConverter::Encoding encodingFromCodePage(int codePage)
{
    switch (codePage) {
    case 65001: return QStringConverter::Utf8;
    case 1200:  return QStringConverter::Utf16LE;
    case 1201:  return QStringConverter::Utf16BE;
    case 932:   return QStringConverter::System;    // Shift-JIS（Windowsのみ）
    default:    return QStringConverter::Utf8;      // fallback
    }
}

void TextCanvas::updateWindowTitle(bool force)
{
    static bool lastWasModified = false;

    bool nowModified = (modifiedCount > 0);
    if (!force && nowModified == lastWasModified)
        return;

	ProfileManager::instance().SetCurrentFilePath(filePath);
    lastWasModified = nowModified;
    QString baseTitle = QFileInfo(QCoreApplication::applicationFilePath()).baseName();
    QString title = QString("%1 - %2").arg(baseTitle, QFileInfo(filePath).fileName());
//    window()->setWindowTitle(title);

           // " - " 以降を削除（以前に追加されていたら）
    int sepIndex = title.indexOf(" - ");
    if (sepIndex != -1) {
        title = title.left(sepIndex);
    }

           // ファイル名のみ（パスは使わない）。Web小説取得中など未保存でも作品名を表示したい場合は
           // titleOverride_（setDisplayTitle()）を優先する
    QString fileName = !titleOverride_.isEmpty()
                           ? titleOverride_
                           : (filePath.isEmpty() ? "無題" : QFileInfo(filePath).fileName());  // ← ファイル名だけ

    if (modifiedCount > 0)
        fileName += "*";

    title += " - " + fileName;
    window()->setWindowTitle(title);
}

void TextCanvas::setDisplayTitle(const QString& title)
{
    titleOverride_ = title;
    updateWindowTitle(true);
}

void TextCanvas::setAssociatedFilePath(const QString& path)
{
    filePath = path;
}

void TextCanvas::cancelLastAutoSavedModification()
{
    if (modifiedCount > 0) {
        modifiedCount--;
        updateWindowTitle();
    }
}

bool TextCanvas::isModified() const {
    return modifiedCount > 0;
}

bool TextCanvas::confirmClose(QWidget* parent)
{
    if (!isModified()) {
        return true;
    }

    QMessageBox::StandardButton reply = QMessageBox::warning(
        parent,
        tr("未保存の変更があります"),
        tr("ファイルは保存されていません。保存しますか？"),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
        QMessageBox::Yes
        );

    if (reply == QMessageBox::Yes) {
        if (!safeOverwriteToFile(filePath)) {  // currentFilePath を保持している前提
            return false;
        }
        return true;
    }

    return (reply == QMessageBox::No);
}

void TextCanvas::openFileWithDialog(QWidget* parent)
{
//    QString initialPath = lastOpenedFolder.isEmpty() ? QDir::homePath() : lastOpenedFolder;
    QString initialPath;
    if (!filePath.isEmpty() && QFile::exists(filePath)) {
        initialPath = QFileInfo(filePath).absolutePath();
    } else {
        initialPath = QDir::homePath();
    }

    QString path = QFileDialog::getOpenFileName(
        parent,
        tr("ファイルを開く"),
        initialPath,
        tr("テキストファイル (*.txt);;すべてのファイル (*)"));

    if (path.isEmpty())
        return;

//           // ✅ フォルダ部分だけ記録
//    lastOpenedFolder = QFileInfo(path).absolutePath();

    if (!QFile::exists(path)) {
        QMessageBox::warning(parent, tr("読み込み失敗"),
                             tr("指定されたファイルが存在しません:\n%1").arg(path));
        return;
    }

    int codepage = detectFileCodePage(path);
    if (codepage == -1) {
        QMessageBox::warning(parent, tr("読み込み失敗"),
                             tr("このファイルは対応していない文字コード形式です:\n%1").arg(path));
        return;
    }

    setFile(path, codepage);
    modifiedCount = 0;
}

void TextCanvas::loadSettings()
{
    QSettings settings("YourApp", "TextEditor");

           // 背景色（デフォルト白）
    darkModeEnabled = settings.value("editor/backgroundColor", false).toBool();
    setDarkMode(darkModeEnabled);

           // フォントサイズ（デフォルト12）
    fontSize = settings.value("editor/fontSize", 12).toInt();

    // 前回開いていたファイルの復元確認。ProfileManagerのMRU（iniファイル・
    // machine/checkCode不一致時に自動リセットされる）を情報源とする。
    // 以前はレジストリ（QSettings("YourApp","TextEditor")）の別リストを見ていたため、
    // exeコピー先やマシンをまたいで残留し「新品フォルダなのに前回ファイルの
    // ダイアログが出る」原因になっていた。
    const auto& mruFiles = ProfileManager::instance().settings().oper.mruFiles;
    if (!mruFiles.isEmpty()) {
        const MruEntry& recent = mruFiles.first();
        if (QFile::exists(recent.filePath)) {
            QMessageBox::StandardButton reply = QMessageBox::question(
                this,
                tr("前回のファイルを開きますか？"),
                tr("前回開いていたファイル：\n\n%1\n\nを再び開きますか？").arg(recent.filePath),
                QMessageBox::Yes | QMessageBox::No
                );

            if (reply == QMessageBox::Yes) {
                int codePage = detectFileCodePage(recent.filePath);
                if (codePage != -1) {
                    setFile(recent.filePath, codePage);
                } else {
                    QMessageBox::warning(this, tr("エラー"),
                                         tr("このファイルは対応していない文字コード形式です:\n%1").arg(recent.filePath));
                }
            }
        }
    }
}

void TextCanvas::saveSettings()
{
    QSettings settings("YourApp", "TextEditor");

           // 背景色とフォントサイズ
    settings.setValue("editor/backgroundColor", darkModeEnabled);
    settings.setValue("editor/fontSize", fontSize);
}

void TextCanvas::showAboutDialog()
{
	QString ver     = MecabDllWrapper::instance().mecabVersion();
	QString verVvox = VoiceVoxCoreWrapper::instance().voicevoxVersion();
	QString verPaud = portaudioVersion();

	// Juman++ バージョン取得（jumanpp --version をワンショット実行）
	QString verJuman = "(未設定)";
	const QString jumanPath = ProfileManager::instance().settings().jyuman.jumanExePath;
	if (!jumanPath.isEmpty()) {
		QProcess p;
		p.start(jumanPath, {"--version"});
		if (p.waitForFinished(2000)) {
			QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
			if (out.isEmpty())
				out = QString::fromUtf8(p.readAllStandardError()).trimmed();
			// 先頭行だけ使う
			verJuman = out.split('\n').first().trimmed();
		} else {
			verJuman = "(取得失敗)";
		}
	}

	// JMdict辞書（jmdict.sqlite）のデータ日付・取得元をmetaテーブルから読む
	QString verJmdict = "(未設定)";
	const QString jmdictPath = ProfileManager::instance().settings().koujien.jmdictDbPath;
	if (!jmdictPath.isEmpty()) {
		QString connName = "AboutDialog_jmdict_meta";
		{
			QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connName);
			db.setDatabaseName(jmdictPath);
			db.setConnectOptions("QSQLITE_OPEN_READONLY");
			if (db.open()) {
				QSqlQuery q(db);
				QString dictDate, sourceProject, sourceRelease;
				if (q.exec("SELECT key, value FROM meta")) {
					while (q.next()) {
						const QString key = q.value(0).toString();
						const QString val = q.value(1).toString();
						if (key == "dict_date") dictDate = val;
						else if (key == "source_project") sourceProject = val;
						else if (key == "source_release") sourceRelease = val;
					}
				}
				if (!dictDate.isEmpty()) {
					verJmdict = dictDate;
					if (!sourceProject.isEmpty())
						verJmdict += QString(" (%1%2)").arg(sourceProject,
							sourceRelease.isEmpty() ? "" : " " + sourceRelease);
				} else {
					verJmdict = "(日付不明・旧形式DB)";
				}
			} else {
				verJmdict = "(取得失敗)";
			}
		}
		QSqlDatabase::removeDatabase(connName);
	}

	// __DATE__ は "Mmm dd yyyy" 形式のコンパイル時定数。末尾4文字がビルド年。
	static const QString buildYear = QString(__DATE__).right(4);
	QString text = QString("qtMeCabon2\nバージョン: %1 Copyright (C) 2025-%2\n"
                           "Build:          %3\n"
                           "MeCab:          %4\n"
                           "VoiceVox-core:  %5\n"
                           "Juman++:        %6\n"
                           "portaudio:      %7\n"
                           "JMdict:         %8"
                           ).arg(APP_VERSION, buildYear, APP_BUILD_REVISION, ver,
                                 verVvox, verJuman, verPaud, verJmdict);

    QMessageBox::about(nullptr, tr("qtMeCabon バージョン情報"), text);
}

void TextCanvas::showMenuPopup() // メニューを開く処理（任意で定義）
{
    QMenu* menu = new QMenu(this);  // heapに確保しておく（popupに必要）
    menu->setStyleSheet(popupMenuStyleSheet(darkModeEnabled));
    QAction* settingsAction = menu->addAction(tr("設定ダイアログを開く"));
    QAction* versionAction = menu->addAction(tr("バージョン情報"));

    // 必要であればセパレーターも追加可能
    // menu->addSeparator();
    connect(settingsAction, &QAction::triggered, this, [this]() {
		SettingsDialog dlg(this);
		dlg.exec();
		if (auto* mw = qobject_cast<MainWindow*>(window()))
			mw->refreshTeikeibun();
    });
    connect(versionAction, &QAction::triggered, this, [this]() {
		showAboutDialog();
//		QMessageBox::about(nullptr, QObject::tr("qtMeCabon バージョン情報"),
//			QObject::tr("qtMeCabon2\nバージョン: 2.0.0\nCopyright (C) 2025"));
    });

	// 三線ボタンの下中央に合わせて表示
//	QPoint globalPos = menuButton->mapToGlobal(
//		QPoint(menuButton->width() / 2, menuButton->height())
//	);
// 事前にサイズを計算（show() しないと sizeHint() が正確に出ない場合もある）
	menu->ensurePolished(); // スタイル反映
	int menuWidth = menu->sizeHint().width();

// ボタンの中央下を基準に、そこからメニュー幅の半分を引いて中央揃え
	QPoint centerBelowButton = mapToGlobal((menuButtonRect().bottomLeft() + menuButtonRect().bottomRight())/2);
	QPoint topLeft = centerBelowButton - QPoint(menuWidth / 2, 0);

//    QPoint menuPos = mapToGlobal((menuButtonRect().bottomLeft() + menuButtonRect().bottomRight())/2);
//    menu->popup(menuPos);  // 非モーダルに表示（クリックしても TextCanvas の mouseReleaseEvent が生きる）
    menu->popup(topLeft);  // 非モーダルに表示（クリックしても TextCanvas の mouseReleaseEvent が生きる）
	selecting = false;  // 選択キャンセル
}

void TextCanvas::setPlaybackLine(int line)
{
    if (line < 0 || line >= static_cast<int>(lines.size())) return;

    // [pauseRace調査] Pause確定後にキュー済みlinePlaybackStartedが遅れて届き、
    // cursorLineがpausedCursorLineを追い越していないか確認するための一時ログ。
    auto st = PlayStateManager::instance().getPlayState();
    qDebug() << "[setPlaybackLine] line=" << line << "prevCursorLine=" << cursorLine
             << "pausedCursorLine=" << pausedCursorLine << "playState=" << (int)st;

    selectionStartLine = line;
    selectionStartColumn = 0;
    selectionEndLine = line;
    selectionEndColumn = getEffectiveLineText(line).length();  // ← ここでOK
	selecting = true;
	cursorLine = line;
	updateMruLine();
	scrollToCursorIfNeeded();
    update();  // 再描画
}

// MecabParserThread::preprocessText()と同じ正規化規則（括弧類→読点、三点リーダ→読点、
// 区切り線2文字以上→読点、空白1文字以上→読点、記号読みテーブル、連続読点の圧縮）を
// 生テキストに適用しつつ、出力の各文字が生テキストの何文字目に対応するかを
// rawIndexForNormChar に記録する。preprocessText()自体は正規表現一括置換で
// 文字数が変わる（複数文字→1文字、あるいは記号読みテーブルで1文字→複数文字）ため、
// 正規化後テキストで見つけた一致位置をそのまま生テキストの列番号として使うと
// ズレる（実際にこのズレで、三点リーダ「……」や区切り線を含む文の反転が
// 途中で欠落する不具合が発生した）。ここで1文字ずつ対応を取りながら変換することで、
// 一致位置を正確に生テキストの列番号へ戻せるようにする。
static QString normalizeForHistoryMatch(const QString& raw, QVector<int>& rawIndexForNormChar)
{
    rawIndexForNormChar.clear();
    QString out;
    out.reserve(raw.size());

    auto appendTouten = [&](int rawIdx) {
        // 連続する読点は1つに圧縮（preprocessTextのreConsecutiveTenと同じ挙動）
        if (!out.isEmpty() && out.back() == QChar(u'、')) return;
        out += QChar(u'、');
        rawIndexForNormChar.append(rawIdx);
    };

    static const QString brackets[] = {
        "「", "」", "（", "）", "『", "』", "【", "】", "《", "》", "〈", "〉"
    };
    auto isBracket = [&](QChar c) -> bool {
        for (const QString& br : brackets) if (br.at(0) == c) return true;
        return false;
    };
    auto isEllipsis = [](QChar c) { return c == u'…' || c == u'‥'; };
    auto isDash     = [](QChar c) {
        return c == u'―' || c == u'━' || c == u'─' || c == u'-';
    };
    auto isSpaceCh  = [](QChar c) { return c.isSpace() || c == QChar(0x3000); };

    const auto& symbolTable = ProfileManager::instance().settings().other.symbolReadingTable;
    const int n = raw.size();
    int i = 0;
    while (i < n) {
        QChar c = raw.at(i);

        // 読みテーブル未登録を含め、同じ記号・句読記号が3文字以上続く場合は
        // preprocessTextと同じく場面区切り（読点1個）として扱う。
        if (c.isPunct() || c.isSymbol()) {
            int j = i + 1;
            while (j < n && raw.at(j) == c) ++j;
            if (j - i >= 3) {
                appendTouten(i);
                i = j;
                continue;
            }
        }

        // 記号読みテーブル登録記号：3文字以上連続→読点、それ以外は登録読みに置換
        bool handled = false;
        for (const auto& entry : symbolTable) {
            if (entry.symbol.isEmpty() || entry.symbol.size() != 1) continue;
            QChar sym = entry.symbol.at(0);
            if (c != sym) continue;
            int j = i;
            while (j < n && raw.at(j) == sym) ++j;
            int runLen = j - i;
            if (runLen >= 3) {
                appendTouten(i);
            } else if (!entry.reading.isEmpty()) {
                for (int k = 0; k < runLen; ++k)
                    for (int ci = 0; ci < entry.reading.size(); ++ci) {
                        out += entry.reading.at(ci);
                        rawIndexForNormChar.append(i + k);
                    }
            } else {
                for (int k = 0; k < runLen; ++k) { out += sym; rawIndexForNormChar.append(i + k); }
            }
            i = j;
            handled = true;
            break;
        }
        if (handled) continue;

        if (isBracket(c)) { appendTouten(i); ++i; continue; }

        if (isEllipsis(c)) {
            int j = i;
            while (j < n && isEllipsis(raw.at(j))) ++j;
            appendTouten(i);
            i = j;
            continue;
        }
        if (isDash(c)) {
            int j = i;
            while (j < n && isDash(raw.at(j))) ++j;
            if (j - i >= 2) appendTouten(i);
            else { out += c; rawIndexForNormChar.append(i); }
            i = j;
            continue;
        }
        if (isSpaceCh(c)) {
            int j = i;
            while (j < n && isSpaceCh(raw.at(j))) ++j;
            appendTouten(i);
            i = j;
            continue;
        }
        if (c == u'、' || c == u'，') { appendTouten(i); ++i; continue; }

        out += c;
        rawIndexForNormChar.append(i);
        ++i;
    }
    return out;
}

// Pause中の履歴ナビ：wakati文字列をoriginalText行内で検索してテキスト選択
// wakatiText（originalText）が行lineNumber（以降複数行にまたがる場合を含む）の
// どの範囲に対応するかを求める。selectByOriginalText()とマウスクリック位置判定
// （selectHistoryEntryAtClick()）の両方から使う共通ロジック。
void TextCanvas::resolveOriginalTextRange(int lineNumber, const QString& wakatiText, const QString& rawText,
                                           int& outStartLine, int& outStartCol,
                                           int& outEndLine, int& outEndCol,
                                           bool* outWasFallback,
                                           int searchFromOffset,
                                           int* outMatchEndOffset)
{
    if (outWasFallback) *outWasFallback = false;
    // lineNumberが範囲外でも最低限カーソル移動はする
    int safeLineNumber = qBound(0, lineNumber, static_cast<int>(lines.size()) - 1);

    // wakatiText（originalText）はKanaConverter::convertNumericText()による数字→カナ変換後の
    // MeCabトークンを連結した文字列であるため、数字を含む文では生テキスト（例："50"）と
    // 一致しない（"ゴジュウ"等に変換済み）。rawText（rawOriginalText、数字変換前の原文）が
    // あれば、行テキストと同じnormalizeForHistoryMatch()を通した上でまず優先的に検索し、
    // 見つからない場合のみ従来のwakatiTextベースの検索にフォールバックする。
    QString rawTarget;
    if (!rawText.isEmpty()) {
        QVector<int> dummyMap;
        rawTarget = normalizeForHistoryMatch(rawText.trimmed(), dummyMap);
    }

    QString target = wakatiText.split(u' ', Qt::SkipEmptyParts).join(QString());
    const QString originalTarget = target; // 部分一致試行でtargetを削る前の推定範囲用
    int col = -1;

    // wakatiText（originalText）はMeCab解析前にMecabParserThread::preprocessText()を
    // 通した後のテキスト（括弧類・三点リーダ・区切り線・空白・記号読みテーブル等が
    // すべて読点「、」等に変換済み）。一方lineTextは実際の表示テキストでこれらの記号は
    // そのまま残っているため、単純なindexOf()では一致しない（括弧のみ対応していた頃は
    // 三点リーダ「……」や区切り線を含む文で不一致→行全体フォールバックになっていた）。
    // normalizeForHistoryMatch()で生テキストにも同じ変換を適用し、正規化後の一致位置を
    // 生テキストの列番号に戻すことで、実際の表示テキスト上の正しい範囲を選択できる。

    // onMecabFeedRequested()は短い行・句読点なしの行を次の物理行と連結して
    // 1チャンクとしてMeCabに渡す（4389〜4431行目付近）ため、originalTextが
    // 開始行(lineNumber)だけでは収まらず次以降の行にまたがっている場合がある。
    // そのため検索対象を開始行から複数行分連結したテキストにし、見つかった
    // オフセットを実際の行番号・列番号に変換し直す（行またぎハイライト対応）。
    // 注意：onMecabFeedRequestedは各行をtrimmed()してから連結してバッファに
    // 積む（4350行目）ため、ここでも同じくtrimmed()した文字列で連結しないと、
    // 行頭の全角インデント等の空白がズレの原因になり、行またぎ部分で一致しなく
    // なる（実際にこのズレで反転が途中で途切れる不具合が発生した）。
    // ただし選択範囲は実際の生テキスト（インデント込み）上の列位置で表す必要が
    // あるため、行頭でトリムされた文字数(leadingTrim)を別途保持し、
    // trimmed済みテキスト内で見つけた列位置に加算して生テキスト上の列に戻す。
    QVector<int> lineLens;              // 各行の正規化後テキストの長さ（オフセット→行変換用）
    QVector<int> leadingTrims;          // 各行の先頭で削られた空白文字数
    QVector<QVector<int>> rawIndexMaps; // 各行の「正規化後の列→trimmed生テキストの列」対応表
    QString combined;
    constexpr int kMaxLinesToMerge = 10;   // 暴走防止の上限
    for (int i = 0; i < kMaxLinesToMerge && (safeLineNumber + i) < static_cast<int>(lines.size()); ++i) {
        QString lt = getEffectiveLineText(safeLineNumber + i);
        int leadingTrim = 0;
        while (leadingTrim < lt.size() && lt.at(leadingTrim).isSpace()) ++leadingTrim;
        QString trimmedLt = lt.trimmed();
        QVector<int> rawIndexMap;
        QString normLt = normalizeForHistoryMatch(trimmedLt, rawIndexMap);
        leadingTrims.append(leadingTrim);
        lineLens.append(normLt.length());
        rawIndexMaps.append(rawIndexMap);
        combined += normLt;
        // 注意：targetがcombinedの先頭から始まるとは限らない（1行目の途中から
        // 始まり2〜3行目にまたがるケースがある）ため、単純に
        // combined.length() >= target.length() では早期打ち切りになり得る
        // （実際にこれが原因で行またぎの一致が見つからないケースが発生した）。
        // kMaxLinesToMerge自体が小さい上限なので、早期終了はせず毎回検索を試みる。
        if (!rawTarget.isEmpty() && combined.indexOf(rawTarget) >= 0) break;
        if (!target.isEmpty() && combined.indexOf(target) >= 0) break;
    }

    // ★数字変換前の原文（rawTarget）を最優先で試す。数字を含む文はwakatiText側が
    // KanaConverterで変換済みのため生テキストと一致せず、この一致が失敗要因になっていた。
    // searchFromOffset以降のみを検索することで、同一文字列が同一行内に複数回出現する場合
    // （例:「一団と、」が2回登場）でも、直前の同一lineNumberチャンクより後ろの出現に
    // 正しく一致させる（呼び出し側はhistorySearchOffsetForChunk()でこれを計算する）。
    if (!rawTarget.isEmpty()) {
        col = combined.indexOf(rawTarget, searchFromOffset);
        if (col >= 0) target = rawTarget;
    }

    int matchCol = -1;  // 部分一致フォールバック時の実際の一致開始位置（終了位置の計算用）
    if (col < 0 && !target.isEmpty()) {
        col = combined.indexOf(target, searchFromOffset);

        if (col < 0) {
            // 先頭トークンを1つずつ削って部分一致を試みる
            QStringList tokens = wakatiText.split(u' ', Qt::SkipEmptyParts);
            while (!tokens.isEmpty() && col < 0) {
                tokens.removeFirst();
                target = tokens.join(QString());
                if (!target.isEmpty())
                    col = combined.indexOf(target, searchFromOffset);
            }
            if (col > searchFromOffset) {
                // ★数字→カナ変換（例:「１０歳」→「ジュッサイ」）等により先頭トークンが
                // 生テキストと文字列一致せず部分一致にフォールバックしたケース。
                // 一致しなかった先頭部分（searchFromOffset〜col）は他のどのチャンクにも
                // 属さない生テキストなので、本チャンクの範囲に含めないとその部分が
                // クリックで選択不能になる（例：「１０歳」をクリックしても無反応）。
                matchCol = col;
                col = searchFromOffset;
            }
        }
    }

    // combined（正規化後）中のオフセットを実際の(行番号, 列番号)に変換する。
    // 正常一致だけでなく、フォールバック時の推定チャンク範囲にも共用する。
    auto resolvePos = [&](int pos, bool isEnd, int& outLine, int& outCol) {
        int remaining = qBound(0, pos, combined.size());
        for (int i = 0; i < lineLens.size(); ++i) {
            if (remaining <= lineLens[i]) {
                outLine = safeLineNumber + i;
                const QVector<int>& map = rawIndexMaps[i];
                int rawCol;
                if (map.isEmpty()) {
                    rawCol = 0;
                } else if (remaining < map.size()) {
                    rawCol = map[remaining];
                } else {
                    rawCol = map.last() + (isEnd ? 1 : 0);
                }
                outCol = leadingTrims[i] + rawCol;
                return;
            }
            remaining -= lineLens[i];
        }
        outLine = safeLineNumber + qMax(0, lineLens.size() - 1);
        outCol = getEffectiveLineText(outLine).length();
    };

    if (col < 0) {
        // 照合不能時も物理行全体を反転しない。直前チャンクの終了位置
        // (searchFromOffset)から、rawTextまたは分かち書き原文の正規化後長さだけを
        // 推定範囲にする。これにより↑ナビ中だけ突然段落全体が反転するのを防ぐ。
        const QString& lengthSource = !rawTarget.isEmpty() ? rawTarget : originalTarget;
        const int estimatedStart = qBound(0, searchFromOffset, combined.size());
        const int estimatedLength = qMax(1, lengthSource.size());
        const int estimatedEnd = qMin(combined.size(), estimatedStart + estimatedLength);
        qDebug() << "[HistoryNav] fallback line highlight: safeLine=" << safeLineNumber
                  << "wakatiText=" << wakatiText << "rawText=" << rawText
                  << "rawTarget=" << rawTarget << "combined=" << combined
                  << "searchFromOffset=" << searchFromOffset
                  << "estimatedRange=" << estimatedStart << estimatedEnd;
        if (outWasFallback) *outWasFallback = true;
        resolvePos(estimatedStart, false, outStartLine, outStartCol);
        resolvePos(estimatedEnd, true, outEndLine, outEndCol);
        // 同じ物理行に複数チャンクがある場合、次チャンクの検索開始位置へ
        // 推定終了位置を渡す。従来は未設定のため毎回0へ戻っていた。
        if (outMatchEndOffset) *outMatchEndOffset = estimatedEnd;
    } else {
        const int matchEndBase = (matchCol >= 0 ? matchCol : col);
        resolvePos(col, false, outStartLine, outStartCol);
        resolvePos(matchEndBase + target.length(), true, outEndLine, outEndCol);
        if (outMatchEndOffset) *outMatchEndOffset = matchEndBase + target.length();
        qDebug() << "[HistoryNav] matched: safeLine=" << safeLineNumber << "col=" << col
                  << "target=" << target << "-> range=(" << outStartLine << "," << outStartCol
                  << ")-(" << outEndLine << "," << outEndCol << ") searchFromOffset=" << searchFromOffset;
    }
}

// playbackHistory内でeと同一lineNumberを共有し、eより前（chunkId昇順で手前）に生成された
// チャンクをすべて順に解決し、その一致終了位置（combined座標）を返す。同一文字列が同一行内に
// 複数回出現するケース（例:「一団と、」が2回登場）で、resolveOriginalTextRange()の単純な
// indexOf(0)が常に最初の出現に一致してしまい、2番目以降のチャンクが誤って1番目の位置に
// ハイライトされる不具合があった。チャンクは生成順=原文中の出現順そのものなので、
// 手前のチャンクの一致終了位置より後ろから検索すれば必ず正しい出現に一致する。
int TextCanvas::historySearchOffsetForChunk(const PlaybackHistoryEntry& e)
{
    const QList<PlaybackHistoryEntry> siblings = playbackHistory.chunksForLine(e.lineNumber);
    int offset = 0;
    for (const PlaybackHistoryEntry& s : siblings) {
        if (s.chunkId == e.chunkId) break;  // 自分自身の手前まで
        int sLine, sCol, eLine, eCol, matchEnd = offset;
        resolveOriginalTextRange(s.lineNumber, s.originalText, s.rawOriginalText,
                                  sLine, sCol, eLine, eCol, nullptr, offset, &matchEnd);
        if (matchEnd > offset) offset = matchEnd;
    }
    return offset;
}

// historySearchOffsetForChunk()の公開ラッパー（textcanvas.h参照）。
int TextCanvas::historySearchOffsetForLineChunk(int lineNumber, uint32_t chunkId)
{
    PlaybackHistoryEntry tmp;
    tmp.lineNumber = lineNumber;
    tmp.chunkId    = chunkId;
    return historySearchOffsetForChunk(tmp);
}

// Pause中の再生履歴ナビ本体。旧実装はhandleNavigationKeys()のKey_Up/Down分岐に
// 直接書かれていたため、InfoWindowが別トップレベルウィンドウでOSキーボード
// フォーカスを持っている間はキーイベントがTextCanvasまで届かず、TextCanvas側の
// 反転表示が全く動かないという不具合があった（InfoWindowのQPlainTextEditが
// Up/Downを自前の通常カーソル移動として消費してしまうため）。
// この関数をpublicに切り出し、InfoWindow側からもフォーカスに関係なく直接
// 呼び出せるようにすることで、どちらのウィンドウがフォーカスを持っていても
// 履歴ナビが機能するようにする。
bool TextCanvas::navigateHistory(int delta)
{
    qDebug() << "[HistoryNav] navigateHistory delta=" << delta
             << "historySize=" << playbackHistory.size() << "idx=" << playbackHistory.currentIndex();
    if (!playbackHistory.navigate(delta)) {
        qDebug() << "[HistoryNav] navigate failed (already at start/end?)";
        return false;
    }
    auto e = playbackHistory.current();
    qDebug() << "[HistoryNav] navigate ok, line=" << e.lineNumber << "text=" << e.originalText;
    selectByOriginalText(e.lineNumber, e.originalText, e.rawOriginalText, historySearchOffsetForChunk(e));
    if (InfoWindow* iw = mainWindow() ? mainWindow()->getInfoWindow() : nullptr)
        iw->scrollToReadingBlock(e.originalText, playbackHistory.newerDuplicateCount(playbackHistory.currentIndex()));
    return true;
}

bool TextCanvas::historyNavigateOnKey(int delta)
{
    auto state = PlayStateManager::instance().getPlayState();
    qDebug() << "[KeyDiag] historyNavigateOnKey delta=" << delta << "playState=" << (int)state;
    if (state == PlayState::Pause) {
        return navigateHistory(delta);
    }
    if (state == PlayState::Play && delta < 0) {
        // ★ Play中にUp相当(delta<0)が来たら自動でPauseへ移行してから前の文へ。
        // setPlayState()はplayStateChangedを同期発火するため、Pause移行ラムダ
        // (pausedCursorLine保存・playbackHistoryのカーソルをcursorLineに同期)が
        // 完了してからnavigateHistory()を呼んでも安全。
        PlayStateManager::instance().setPlayState(PlayState::Pause);
        return navigateHistory(delta);
    }
    return false;
}

bool TextCanvas::returnToPausedPosition()
{
    if (PlayStateManager::instance().getPlayState() != PlayState::Pause) return false;
    if (pausedHistoryIndex_ < 0) return false;

    playbackHistory.setCurrentIndex(pausedHistoryIndex_);
    auto e = playbackHistory.current();
    if (!e.isValid()) return false;

    qDebug() << "[HistoryNav] returnToPausedPosition idx=" << pausedHistoryIndex_
             << "line=" << e.lineNumber << "text=" << e.originalText;
    selectByOriginalText(e.lineNumber, e.originalText, e.rawOriginalText, historySearchOffsetForChunk(e));
    // ★ selectByOriginalText()はcursorLineを選択範囲の終了行(selectionEndLine)にするため、
    // 複数行にまたがるチャンクだとcursorLineがe.lineNumber（＝Pause時にpausedCursorLineへ
    // 記録された値）とズレる。onChunkPlaybackStarted()と同様にここでも合わせ直さないと、
    // Key_Rightでポーズ位置へ戻った直後にhasCursorMovedSincePause()が誤ってtrueになり、
    // もう一度Key_Rightで再開してもシームレス再開にならず毎回フルリスタートしてしまう。
    syncCursorLineForPlayback(e.lineNumber);
    if (InfoWindow* iw = mainWindow() ? mainWindow()->getInfoWindow() : nullptr)
        iw->scrollToReadingBlock(e.originalText, playbackHistory.newerDuplicateCount(pausedHistoryIndex_));
    return true;
}

void TextCanvas::selectByOriginalText(int lineNumber, const QString& wakatiText, const QString& rawText, int searchFromOffset)
{
    resolveOriginalTextRange(lineNumber, wakatiText, rawText,
                              selectionStartLine, selectionStartColumn,
                              selectionEndLine, selectionEndColumn,
                              nullptr, searchFromOffset);
    selecting = true;
    cursorLine   = selectionEndLine;
    cursorColumn = selectionEndColumn;
    scrollToCursorIfNeeded();
    update();
}

// Pause中：クリック位置(line, column)がどの再生履歴チャンク(読み上げ単位＝文)に
// 属するかを再生履歴から求め、見つかればselectByOriginalText相当の反転表示を行い、
// Up/Downナビゲーションがそのチャンクから続けられるようhistoryのcurrentIndexも
// 同期する。該当行がまだ再生されていない場合や、クリック位置がどのチャンクの
// 範囲にも当たらない場合はfalseを返し、呼び出し側で通常のドラッグ選択にフォールバックする。
//
// onMecabFeedRequested()は短い行・句読点なしの行を次の物理行と連結して1チャンクとして
// 読み上げるため、チャンクの開始行(entry.lineNumber)がクリックした行より前になっている
// ことがある。そのためクリック行だけでなく、resolveOriginalTextRangeの最大連結行数
// (kMaxLinesToMerge)分だけ遡って開始行の候補を探す。
bool TextCanvas::selectHistoryEntryAtClick(int lineNumber, int column)
{
    constexpr int kMaxLinesToMerge = 10; // resolveOriginalTextRange()と合わせる

    // 同一lineNumberを共有する複数チャンク（短い行の断片分割等でmecabSentenceStartLine_が
    // 同じ物理行になるケースがある）に対しresolveOriginalTextRangeがテキスト一致に失敗すると、
    // 全チャンクが同一の「行全体」フォールバック範囲になり、クリック位置に関係なく常に
    // 先頭のチャンク(i=0)がマッチしてしまう＝クリックしたのと無関係な文がInfoWindowに
    // 表示される不具合があった。これを避けるため、まず「テキスト一致に成功した（フォール
    // バックでない）候補」だけを対象に探し、それで見つからない場合のみフォールバック候補も
    // 許容する2パス構成にする（フォールバックはグループ内チャンクが1個だけの場合は安全なので
    // 実害はない）。
    for (bool allowFallback : {false, true}) {
        for (int startLine = lineNumber;
             startLine >= 0 && startLine > lineNumber - kMaxLinesToMerge;
             --startLine) {
            const QList<PlaybackHistoryEntry> chunks = playbackHistory.chunksForLine(startLine);
            if (chunks.isEmpty()) continue;
            const int firstIdx = playbackHistory.firstIndexForLine(startLine);

            for (int i = 0; i < chunks.size(); ++i) {
                const PlaybackHistoryEntry& e = chunks[i];
                if (e.originalText.isEmpty()) continue;
                int sLine, sCol, eLine, eCol;
                bool wasFallback = false;
                // 同一行内に同じ文字列が複数回出現するケース（例:「一団と、」が2回）に備え、
                // 手前の同一lineNumberチャンクの一致終了位置より後ろから検索する
                int searchFrom = historySearchOffsetForChunk(e);
                resolveOriginalTextRange(e.lineNumber, e.originalText, e.rawOriginalText, sLine, sCol, eLine, eCol, &wasFallback, searchFrom);
                if (eLine == sLine) eCol = std::max(eCol, sCol + 1); // 幅0の範囲を救済

                bool afterStart = (lineNumber > sLine) || (lineNumber == sLine && column >= sCol);
                bool beforeEnd  = (lineNumber < eLine) || (lineNumber == eLine && column < eCol);
                bool bracket = afterStart && beforeEnd;
                qDebug() << "[HistoryNav] click candidate startLine=" << startLine << "i=" << i << "/" << chunks.size()
                         << "text=" << e.originalText << "range=(" << sLine << "," << sCol << ")-(" << eLine << "," << eCol
                         << ") click=(" << lineNumber << "," << column << ") bracket=" << bracket
                         << "wasFallback=" << wasFallback << "allowFallback=" << allowFallback << "searchFrom=" << searchFrom;
                if (!bracket) continue;
                if (wasFallback && chunks.size() > 1 && !allowFallback) continue;  // 曖昧なフォールバックは1巡目では採用しない

                selectByOriginalText(e.lineNumber, e.originalText, e.rawOriginalText, searchFrom);
                if (firstIdx >= 0) playbackHistory.setCurrentIndex(firstIdx + i);

                // 再生チャンク内をMeCabの表層形単位でたどり、クリックされた1語を
                // 誤読報告の対象として保持する。見つからない（空白・正規化差など）
                // 場合は空にし、報告ダイアログ側で選び直せるようにする。
                misreadTargetSurface_.clear();
                int tokenSearchFrom = searchFrom;
                int previousTokenSearchFrom = searchFrom;
                const QStringList tokenSurfaces = e.originalText.split(u' ', Qt::SkipEmptyParts);
                for (int tokenIndex = 0; tokenIndex < tokenSurfaces.size(); ++tokenIndex) {
                    const QString& surface = tokenSurfaces[tokenIndex];
                    const int thisTokenSearchFrom = tokenSearchFrom;
                    int tsLine, tsCol, teLine, teCol, tokenMatchEnd = tokenSearchFrom;
                    bool tokenFallback = false;
                    resolveOriginalTextRange(e.lineNumber, surface, surface,
                                             tsLine, tsCol, teLine, teCol,
                                             &tokenFallback, tokenSearchFrom, &tokenMatchEnd);
                    const bool tokenAfterStart = (lineNumber > tsLine) ||
                                                 (lineNumber == tsLine && column >= tsCol);
                    const bool tokenBeforeEnd = (lineNumber < teLine) ||
                                                (lineNumber == teLine && column < teCol);
                    if (!tokenFallback && tokenAfterStart && tokenBeforeEnd) {
                        misreadTargetSurface_ = surface;
                        selectionStartLine = tsLine;
                        selectionStartColumn = tsCol;
                        selectionEndLine = teLine;
                        selectionEndColumn = teCol;

                        // 固有名詞等が同じ表層形の連続トークンへ分割された場合
                        // （例: 猫猫 -> 猫 + 猫）、片方だけでなく連続部分を誤読対象にする。
                        // 異なる表層形まで自動結合すると通常の分かち書きを壊すため、
                        // ここでは同一表層が隣接する場合だけを安全にまとめる。
                        int repeatedFirst = tokenIndex;
                        int repeatedLast = tokenIndex;
                        while (repeatedFirst > 0 && tokenSurfaces[repeatedFirst - 1] == surface)
                            --repeatedFirst;
                        while (repeatedLast + 1 < tokenSurfaces.size() &&
                               tokenSurfaces[repeatedLast + 1] == surface)
                            ++repeatedLast;
                        if (repeatedFirst != repeatedLast) {
                            const QString repeatedSurface = surface.repeated(repeatedLast - repeatedFirst + 1);
                            const int repeatedSearchFrom = repeatedFirst < tokenIndex
                                ? previousTokenSearchFrom : thisTokenSearchFrom;
                            int rsLine, rsCol, reLine, reCol, repeatedMatchEnd = repeatedSearchFrom;
                            bool repeatedFallback = false;
                            resolveOriginalTextRange(e.lineNumber, repeatedSurface, repeatedSurface,
                                                     rsLine, rsCol, reLine, reCol,
                                                     &repeatedFallback, repeatedSearchFrom,
                                                     &repeatedMatchEnd);
                            if (!repeatedFallback) {
                                misreadTargetSurface_ = repeatedSurface;
                                selectionStartLine = rsLine;
                                selectionStartColumn = rsCol;
                                selectionEndLine = reLine;
                                selectionEndColumn = reCol;
                            }
                        }
                        selecting = true;
                        cursorLine = selectionEndLine;
                        cursorColumn = selectionEndColumn;
                        update();
                        break;
                    }
                    previousTokenSearchFrom = thisTokenSearchFrom;
                    if (tokenMatchEnd > tokenSearchFrom) tokenSearchFrom = tokenMatchEnd;
                }
                if (InfoWindow* iw = mainWindow() ? mainWindow()->getInfoWindow() : nullptr)
                    iw->scrollToReadingBlock(e.originalText, firstIdx >= 0 ? playbackHistory.newerDuplicateCount(firstIdx + i) : 0);
                return true;
            }
        }
    }
    // ★再生履歴バッファは直近100チャンクしか保持しない（PlaybackHistoryBuffer::push）ため、
    // 一時停止中に長時間スクロールして遡り、履歴から溢れた古い箇所をクリックした場合は
    // ここで必ずfalseになる（InfoWindowの該当部分スクロールも行われない）。
    qDebug() << "[HistoryNav] selectHistoryEntryAtClick: no matching chunk for line=" << lineNumber
             << "col=" << column << "historySize=" << playbackHistory.size();
    return false;
}

#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
// Pause中のハイライト箇所（履歴エントリ or マウス選択）を確認DBに登録
void TextCanvas::registerCurrentSelectionToConfirmDb()
{
    // Pause中はハイライト行（再生履歴）も対象。明示的マウス選択がなくても登録可。
    auto regState = PlayStateManager::instance().getPlayState();
    bool isPaused = regState == PlayState::Pause;
    bool isStopped = regState == PlayState::Stop;
    if (!selecting && !isPaused && !isStopped) {
        qDebug() << "[ConfirmReg] 選択なし";
        return;
    }

    // 履歴エントリを優先して使う（同一行番号の全チャンクを結合）
    PlaybackHistoryEntry he = playbackHistory.currentLine();
    qDebug() << "[ConfirmReg] selecting=" << selecting << "isPaused=" << isPaused
             << "historyValid=" << he.isValid() << "historyLine=" << he.lineNumber
             << "selectionStartLine=" << selectionStartLine
             << "originalText=" << he.originalText.left(30);

    // マウス選択の場合：選択行が履歴と異なれば選択テキストで上書き
    if (selecting && (!he.isValid() || selectionStartLine != he.lineNumber)) {
        QString selText = getSelectedText();
        qDebug() << "[ConfirmReg] 選択テキストで上書き:" << selText.left(30);
        he.lineNumber   = selectionStartLine;
        he.originalText = selText;
        he.mecabKana    = QString();
        he.voicevoxKana = QString();
    }

    if (he.originalText.isEmpty()) {
        qDebug() << "[ConfirmReg] originalText empty → 登録スキップ";
        return;
    }
    qDebug() << "[ConfirmReg] 登録対象:" << he.originalText.left(40) << "line=" << he.lineNumber;

    confirmDb_.createTables();

    // original_sentence に登録
    OriginalSentence os;
    os.idfilePath       = 0;
    os.lineNumber       = he.lineNumber;
    os.status           = 0;
    os.createdAt        = static_cast<int>(QDateTime::currentSecsSinceEpoch());
    os.originalSentence = he.originalText;
    if (!confirmDb_.insertOriginalSentence(os)) {
        qWarning() << "[ConfirmReg] insertOriginalSentence failed";
        return;
    }

    // トークン配列をJSONに格納して文章単位で1件登録
    QStringList surfaces  = he.originalText.split(u' ');   // KeepEmptyParts: 位置対応を保持
    QStringList readings  = he.mecabKana.split(u' ');      // KeepEmptyParts: CVS除去後も位置対応を保持
    QStringList baseForms = he.mecabBaseForm.split(u' ');  // 原形リスト
    static const QRegularExpression reKanji("[一-龯々〆ヵヶ]");

    QJsonArray tokensArray;
    for (int i = 0; i < surfaces.size(); ++i) {
        const QString& surface = surfaces[i];
        if (surface.isEmpty() || surface == "ンテウト" || surface == "ンテク") continue;
        QJsonObject tok;
        tok["surface"] = surface;
        // "×" は未知語プレースホルダー（MecabParserThread で挿入）→ 空として記録
        const QString r = (i < readings.size()) ? readings[i] : QString();
        tok["mecab"]   = (r == "×") ? QString() : r;
        tok["kanji"]   = reKanji.match(surface).hasMatch();
        // 原形が表層形と異なる場合のみ保存（辞書検索フォールバック用）
        const QString bf = (i < baseForms.size()) ? baseForms[i] : QString();
        if (!bf.isEmpty() && bf != surface)
            tok["base"] = bf;
        tokensArray.append(tok);
    }

    QJsonObject rj;
    rj["source"]       = "manual_pause";
    rj["example"]      = surfaces.join(QString());  // 連続文字列で保存
    rj["tokens"]       = tokensArray;
    rj["voicevoxKana"] = he.voicevoxKana;  // VoiceVox per-token アライメント用
    QString readingsJson = QString::fromUtf8(QJsonDocument(rj).toJson(QJsonDocument::Compact));

    // 文章を1件だけ unconfirmed_word に登録
    UnconfirmedWord uw;
    uw.status             = 0;
    uw.idoriginalSentence = he.lineNumber;
    uw.originalWord       = surfaces.join(QString());  // 文章全体
    uw.correctedReading   = QString();
    uw.mecabReading       = he.mecabKana;
    uw.voicevoxReading    = he.voicevoxKana;
    uw.readingsJson       = readingsJson;

    // カナのみ・記号のみは確認不要なので登録しない
    static const QRegularExpression reNeedsConfirm("[一-龯々〆ヵヶa-zA-Zａ-ｚＡ-Ｚ]");
    if (!reNeedsConfirm.match(uw.originalWord).hasMatch()) {
        QMessageBox::information(this, tr("登録不要"),
            tr("「%1」は漢字・英字を含まないため確認リストへの登録は不要です。").arg(uw.originalWord));
        return;
    }

    bool alreadyExisted = false;
    if (confirmDb_.insertUnconfirmedWord(uw, &alreadyExisted)) {
        if (alreadyExisted) {
            QMessageBox::information(this, tr("登録済み"),
                tr("「%1」は既に確認リストに登録されています。").arg(uw.originalWord));
        } else {
            qDebug() << "[ConfirmReg] 登録完了 line=" << he.lineNumber << he.originalText;
        }
    } else {
        qWarning() << "[ConfirmReg] insertUnconfirmedWord failed";
    }
}
#endif // WakatiCorrectionWidget/確認キュー機能 無効化ここまで

// 自動収集FIFO(pending_review)の各例について、現在の辞書/ContextReadingDb/VocabularyDbで
// target_surfaceの読みを再計算する。BERT判定は442MBモデルの初回ロードコストが大きく、
// このプリフィルタでは対象外とする（BERTでのみ解消済みの例は従来通りダイアログに残る＝
// 安全側に倒す。誤って「解消済み」と見誤って隠すよりは、多少見送りが残る方が良いため）。
// 対象トークンが現在の分かち書きで見つからない、または読みを特定できない場合は
// 空文字列を返し、呼び出し側はダイアログ表示を維持する。
// ctxDb/vocabDbは呼び出し側でキャッシュロード済みのインスタンスを使い回すことを想定する
// （毎回newすると数百件のプリスキャンでSQLite接続・オンメモリキャッシュ構築を繰り返し無駄になる）。
static QString computeCurrentPipelineReading(ContextReadingDb& ctxDb, VocabularyDb& vocabDb,
                                              const QString& contextText, const QString& targetSurface)
{
    if (contextText.isEmpty() || targetSurface.isEmpty()) return QString();
    const auto candidates = runNBestAnalysis(contextText, 1);
    if (candidates.isEmpty()) return QString();
    const auto& c = candidates.first();

    int targetIdx = -1;
    for (int i = 0; i < c.surfaces.size(); ++i) {
        if (c.surfaces[i] == targetSurface) { targetIdx = i; break; }
    }
    // 単一トークンで見つからない場合はContextReadingDbのsurface照合単位と
    // 揃わない（複合語化/分割変化等）ため、判定不能として空文字列を返す。
    if (targetIdx < 0) return QString();

    auto fieldsAt = [&](int i) { return c.features.value(i).split(u','); };
    auto readingAt = [&](int i) -> QString {
        const QStringList f = fieldsAt(i);
        return (f.size() > 7 && f[7] != QStringLiteral("*")) ? f[7] : QString();
    };
    auto baseAt = [&](int i) -> QString {
        const QStringList f = fieldsAt(i);
        return (f.size() > 6 && f[6] != QStringLiteral("*")) ? f[6] : c.surfaces.value(i);
    };

    const QString mecabReading = readingAt(targetIdx);
    if (mecabReading.isEmpty()) return QString();

    ContextQuery ctxQuery;
    ctxQuery.surface = targetSurface;
    ctxQuery.pos = QString::number(c.posids.value(targetIdx, 0));
    ctxQuery.originalReading = mecabReading;
    for (int idx = targetIdx - 1; idx >= 0 && ctxQuery.prevPos.size() < ContextReadingDb::LINK_MAX; --idx) {
        ctxQuery.prevPos.append(QString::number(c.posids.value(idx, 0)));
        ctxQuery.prevSurface.append(baseAt(idx));
    }
    for (int idx = targetIdx + 1; idx < c.surfaces.size() && ctxQuery.nextPos.size() < ContextReadingDb::LINK_MAX; ++idx) {
        ctxQuery.nextPos.append(QString::number(c.posids.value(idx, 0)));
        ctxQuery.nextSurface.append(baseAt(idx));
    }

    const QString ctxReading = ctxDb.lookup(ctxQuery);
    if (!ctxReading.isEmpty())
        return KanaConverter::hiraganaToKatakana(ctxReading);

    Vocabulary vquery;
    vquery.surface = targetSurface;
    vquery.pos = ctxQuery.pos;
    vquery.prev_pos = ctxQuery.prevPos.isEmpty() ? QString() : ctxQuery.prevPos.first();
    vquery.next_pos = ctxQuery.nextPos.isEmpty() ? QString() : ctxQuery.nextPos.first();
    Vocabulary vresult;
    if (vocabDb.lookupReading(vresult, vquery))
        return KanaConverter::hiraganaToKatakana(vresult.reading);

    return KanaConverter::hiraganaToKatakana(mecabReading);
}

// 確認済み文例との文脈距離を計算する。自動スキップを許可する語彙は判定器側で
// 明示し、別読みの文例にも近い曖昧例は必ず確認画面へ残す。
static MisreadContextDecision evaluatePendingContextSimilarity(QSqlDatabase& db,
                                                                const QString& contextText,
                                                                const QString& targetSurface,
                                                                const QString& currentReading,
                                                                const QVector<MisreadContextSample>& pendingReferences = {},
                                                                MisreadContextSample* candidateOut = nullptr)
{
    const auto parsed = runNBestAnalysis(contextText, 1);
    if (parsed.isEmpty()) {
        MisreadContextDecision d; d.reason = QStringLiteral("N-best解析失敗"); return d;
    }
    const auto& c = parsed.first();
    const MisreadContextSample candidate = MisreadContextEvaluator::fromTokens(
        targetSurface, currentReading, c.surfaces, c.features);
    if (candidateOut) *candidateOut = candidate;

    QVector<MisreadContextSample> references;
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT i.id,i.correct_reading,c.tokens_json FROM imports i "
        "JOIN candidates c ON c.id=(SELECT c2.id FROM candidates c2 "
        "WHERE c2.import_id=i.id AND c2.is_correct=1 ORDER BY c2.rank LIMIT 1) "
        "WHERE i.target_surface=? AND i.correct_reading<>''"));
    q.addBindValue(targetSurface);
    if (q.exec()) {
        while (q.next()) {
            references.append(MisreadContextEvaluator::fromTokensJson(
                targetSurface, q.value(1).toString(), q.value(2).toString(), q.value(0).toLongLong()));
        }
    }
    references += pendingReferences;
    return MisreadContextEvaluator::evaluate(candidate, references);
}

static QString serializePendingContextSample(const MisreadContextSample& sample)
{
    QJsonObject root;
    root.insert(QStringLiteral("target"), sample.target);
    root.insert(QStringLiteral("reading"), sample.reading);
    root.insert(QStringLiteral("targetIndex"), sample.targetIndex);
    QJsonArray tokens;
    for (const MisreadContextToken& token : sample.tokens) {
        QJsonObject item;
        item.insert(QStringLiteral("surface"), token.surface);
        item.insert(QStringLiteral("base"), token.base);
        item.insert(QStringLiteral("posMajor"), token.posMajor);
        item.insert(QStringLiteral("posSub"), token.posSub);
        tokens.append(item);
    }
    root.insert(QStringLiteral("tokens"), tokens);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

static MisreadContextSample deserializePendingContextSample(const QString& json)
{
    MisreadContextSample sample;
    const QJsonObject root = QJsonDocument::fromJson(json.toUtf8()).object();
    sample.target = root.value(QStringLiteral("target")).toString();
    sample.reading = root.value(QStringLiteral("reading")).toString();
    sample.targetIndex = root.value(QStringLiteral("targetIndex")).toInt(-1);
    for (const QJsonValue& value : root.value(QStringLiteral("tokens")).toArray()) {
        const QJsonObject item = value.toObject();
        MisreadContextToken token;
        token.surface = item.value(QStringLiteral("surface")).toString();
        token.base = item.value(QStringLiteral("base")).toString();
        token.posMajor = item.value(QStringLiteral("posMajor")).toString();
        token.posSub = item.value(QStringLiteral("posSub")).toString();
        sample.tokens.append(token);
    }
    return sample;
}

// 誤読レポート機能：Pause中にカーソル上下で選んだ文（＋直前の文）について、
// infoウィンドウのログ（MeCab/Juman++/DB補正/VoiceVox/最終読み）をそのまま
// テキストファイルに追記する。辞書やコードの不備調査用に、後でまとめてClaudeに渡す想定。
void TextCanvas::exportMisreadReport()
{
    // 非モーダル表示中もメイン画面を操作できるため、ショートカット等による
    // 誤読レポートダイヤログの二重起動を防ぐ。
    if (misreadReportDialogOpen_) return;

    // FIFO連続確認中(前の例を登録/スキップして次へ進む場合)は現在の再生位置ではなく
    // pending_reviewから直接次の例を取得するため、Pause/Stop状態は不要。
    // これにより裏で再生を継続したままFIFO確認を連続で進められる。
    if (!pendingReviewContinuous_) {
        auto regState = PlayStateManager::instance().getPlayState();
        bool isPaused = regState == PlayState::Pause;
        bool isStopped = regState == PlayState::Stop;
        if (!isPaused && !isStopped) {
            QMessageBox::information(this, tr("誤読レポート"),
                tr("Pause中にカーソル上下で対象の文を選んでから実行してください。"));
            return;
        }
    }

    // 自動収集FIFOは通常の誤読レポートとは別に保持し、Ctrl+Insを押した時だけ
    // 古い未確認例からレビューする。Noなら従来どおり現在選択中の文を登録する。
    qlonglong pendingReviewId = 0;
    QString pendingTargetSurface;
    bool pendingIsReference = false;
    bool pendingIsReferenceOutlier = false;
    bool pendingIsOtherOutlier = false;
    int pendingReferenceSupport = 0;
    double pendingDivergence = 100.0;
    PlaybackHistoryEntry reportPreviousEntry = playbackHistory.previousEntry();
    PlaybackHistoryEntry reportCurrentEntry = playbackHistory.current();
    PlaybackHistoryEntry reportNextEntry = playbackHistory.nextEntry();
    const bool reopeningSameContext = reopenMisreadSameContext_;
    if (reopeningSameContext) {
        reportPreviousEntry.originalText = reopenMisreadPreviousText_;
        reportCurrentEntry.originalText = reopenMisreadCurrentText_;
        reportCurrentEntry.rawOriginalText = reopenMisreadCurrentText_;
        reportNextEntry.originalText = reopenMisreadNextText_;
        reportPreviousEntry.lineNumber = reopenMisreadPreviousText_.isEmpty() ? -1 : reopenMisreadLineNumber_ - 1;
        reportCurrentEntry.lineNumber = reopenMisreadLineNumber_;
        reportCurrentEntry.chunkId = reopenMisreadChunkId_;
        reportNextEntry.lineNumber = reopenMisreadNextText_.isEmpty() ? -1 : reopenMisreadLineNumber_ + 1;
        reopenMisreadSameContext_ = false;
    }
    auto entryFromPhysicalLine = [&](int line) {
        PlaybackHistoryEntry entry;
        if (line < 0 || line >= totalLines()) return entry;
        const QString rawLine = getEffectiveLineText(line);
        if (rawLine.trimmed().isEmpty()) return entry;
        entry.lineNumber = line;
        entry.rawOriginalText = rawLine;
        const auto parsed = runNBestAnalysis(rawLine, 1);
        entry.originalText = parsed.isEmpty()
            ? rawLine
            : parsed.first().surfaces.join(QStringLiteral(" "));
        return entry;
    };
    bool hasCurrentReportEntry =
        reportCurrentEntry.isValid() && !reportCurrentEntry.originalText.isEmpty();
    QString pendingObservedReading;
    bool pendingQueueAvailable = false;
    int pendingCountAtOpen = 0;
    int heldCountAtOpen = 0;
    int baselineOutlierCountAtOpen = 0;
    int otherOutlierCountAtOpen = 0;
    bool reviewingHeld = pendingReviewHeldMode_;
    bool selectionLineFallback = false;

    // Pause直後などは選択行が更新済みでも playbackHistory が一つ前のチャンクを
    // 指していることがある。先に選択行を復元しないと、通常の誤読レポートなのに
    // 「履歴なし」と判定され、自動収集FIFOの全件整理をGUIスレッドで開始してしまう。
    // DBを開く前に現在の選択を確定し、通常レポートではFIFOへ入らないようにする。
    if (!pendingReviewContinuous_ && !reopeningSameContext &&
        !misreadTargetSurface_.isEmpty() &&
        selectionStartLine >= 0 && selectionStartLine < totalLines()) {
        QString historyPlain = reportCurrentEntry.originalText;
        historyPlain.remove(u' ');
        QString historyRaw = reportCurrentEntry.rawOriginalText;
        historyRaw.remove(u' ');
        if (!historyPlain.contains(misreadTargetSurface_) &&
            !historyRaw.contains(misreadTargetSurface_)) {
            reportPreviousEntry = entryFromPhysicalLine(selectionStartLine - 1);
            reportCurrentEntry = entryFromPhysicalLine(selectionStartLine);
            reportNextEntry = entryFromPhysicalLine(selectionStartLine + 1);
            selectionLineFallback = reportCurrentEntry.isValid() &&
                                    !reportCurrentEntry.originalText.isEmpty();
            hasCurrentReportEntry = selectionLineFallback;
            qDebug() << "[MisreadReport] restore selected physical line before FIFO check"
                     << selectionStartLine << reportCurrentEntry.originalText;
        }
    }
    QVector<AutoCorpusEmission> autoConfirmedCorpusBlocks;
    // 通常の選択行レポートは自動収集DBを必要としない。バックグラウンド収集が
    // SQLiteを使用中でもダイアログを待たせず、FIFOを明示的に開く時だけDBへ入る。
    if (pendingReviewContinuous_ || !hasCurrentReportEntry) {
        const QString dbPath = QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite"));
        const QString conn = QStringLiteral("pending_fifo_open_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            if (db.open()) {
                QSqlQuery contextSchema(db);
                contextSchema.exec(QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS pending_review_context_decisions ("
                    "pending_review_id INTEGER PRIMARY KEY, target_surface TEXT NOT NULL, "
                    "current_reading TEXT, nearest_import_id INTEGER, same_reading_distance REAL, "
                    "other_reading_distance REAL, auto_skipped INTEGER NOT NULL DEFAULT 0, "
                    "reason TEXT, calculated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
                QSet<QString> contextDecisionColumns;
                if (contextSchema.exec(QStringLiteral("PRAGMA table_info(pending_review_context_decisions)"))) {
                    while (contextSchema.next()) contextDecisionColumns.insert(contextSchema.value(1).toString());
                }
                if (!contextDecisionColumns.contains(QStringLiteral("sample_json")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN sample_json TEXT"));
                if (!contextDecisionColumns.contains(QStringLiteral("cache_signature")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN cache_signature TEXT"));
                if (!contextDecisionColumns.contains(QStringLiteral("evaluation_version")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN evaluation_version INTEGER NOT NULL DEFAULT 0"));
                if (!contextDecisionColumns.contains(QStringLiteral("baseline_outlier")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN baseline_outlier INTEGER NOT NULL DEFAULT 0"));
                if (!contextDecisionColumns.contains(QStringLiteral("other_outlier")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN other_outlier INTEGER NOT NULL DEFAULT 0"));
                if (!contextDecisionColumns.contains(QStringLiteral("outlier_score")))
                    contextSchema.exec(QStringLiteral(
                        "ALTER TABLE pending_review_context_decisions ADD COLUMN outlier_score REAL NOT NULL DEFAULT 0"));
                contextSchema.exec(QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS pending_review_deferred_recalc ("
                    "reference_pending_id INTEGER PRIMARY KEY, "
                    "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
                contextSchema.exec(QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS app_data_migrations ("
                    "name TEXT PRIMARY KEY, applied_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
                QSqlQuery migrationCheck(db);
                migrationCheck.prepare(QStringLiteral(
                    "SELECT 1 FROM app_data_migrations WHERE name='clear_unverified_following_text_v1'"));
                if (migrationCheck.exec() && !migrationCheck.next()) {
                    db.transaction();
                    QSqlQuery migration(db);
                    bool migrationOk = migration.exec(QStringLiteral(
                        "UPDATE pending_review SET following_text=NULL"));
                    QSqlQuery importsTableCheck(db);
                    const bool hasImportsTable = importsTableCheck.exec(QStringLiteral(
                        "SELECT 1 FROM sqlite_master WHERE type='table' AND name='imports'"))
                        && importsTableCheck.next();
                    if (migrationOk && hasImportsTable) {
                        migrationOk = migration.exec(QStringLiteral(
                            "UPDATE pending_review SET status='pending',reviewed_at=NULL "
                            "WHERE EXISTS (SELECT 1 FROM imports i WHERE i.provenance='corrected_nbest' "
                            "AND i.target_surface=pending_review.target_surface "
                            "AND REPLACE(REPLACE(i.target_text,' ',''),'　','')="
                            "REPLACE(REPLACE(pending_review.target_text,' ',''),'　',''))"));
                        migrationOk = migrationOk && migration.exec(QStringLiteral(
                            "DELETE FROM candidates WHERE import_id IN ("
                            "SELECT id FROM imports WHERE provenance='corrected_nbest')"));
                        migrationOk = migrationOk && migration.exec(QStringLiteral(
                            "DELETE FROM imports WHERE provenance='corrected_nbest'"));
                    }
                    migrationOk = migrationOk &&
                        migration.exec(QStringLiteral(
                            "UPDATE pending_review SET status='pending',reviewed_at=NULL "
                            "WHERE status='context_redundant'")) &&
                        migration.exec(QStringLiteral("DELETE FROM pending_review_context_decisions")) &&
                        migration.exec(QStringLiteral(
                            "INSERT INTO app_data_migrations(name) VALUES('clear_unverified_following_text_v1')"));
                    if (migrationOk) db.commit(); else db.rollback();
                }
                // 旧版の部分文字列判定で、単字（例: 力）が複合語（魔力など）
                // の内部に一致して収集された行をFIFOから除外する。データは削除せず
                // 状態を残すので、必要ならDB上で追跡できる。
                QList<qlonglong> invalidTokenBoundaryIds;
                QList<qlonglong> multipleTargetIds;
                QSqlQuery boundaryQuery(db);
                if (boundaryQuery.exec(QStringLiteral(
                        "SELECT id,target_surface,previous_text,target_text,following_text "
                        "FROM pending_review p WHERE status='pending' AND NOT EXISTS ("
                        "SELECT 1 FROM pending_review_context_decisions d "
                        "WHERE d.pending_review_id=p.id AND d.sample_json IS NOT NULL "
                        "AND d.sample_json<>'')"))) {
                    while (boundaryQuery.next()) {
                        const QString target = boundaryQuery.value(1).toString();
                        auto countTargetSpans = [&target](const QString& text) {
                            const QStringList tokens = text.split(u' ', Qt::SkipEmptyParts);
                            int count = 0;
                            for (int first = 0; first < tokens.size(); ++first) {
                                QString joined;
                                for (int i = first; i < tokens.size(); ++i) {
                                    joined += tokens[i];
                                    if (joined == target) { ++count; break; }
                                    if (!target.startsWith(joined)) break;
                                }
                            }
                            return count;
                        };
                        const int targetTextCount = countTargetSpans(boundaryQuery.value(3).toString());
                        const int contextCount = countTargetSpans(boundaryQuery.value(2).toString())
                            + targetTextCount
                            + countTargetSpans(boundaryQuery.value(4).toString());
                        const qlonglong id = boundaryQuery.value(0).toLongLong();
                        if (targetTextCount == 0)
                            invalidTokenBoundaryIds.append(id);
                        else if (contextCount > 1)
                            multipleTargetIds.append(id);
                    }
                }
                QSqlQuery invalidateQuery(db);
                invalidateQuery.prepare(QStringLiteral(
                    "UPDATE pending_review SET status='invalid_token_boundary', reviewed_at=CURRENT_TIMESTAMP WHERE id=?"));
                for (qlonglong id : invalidTokenBoundaryIds) {
                    invalidateQuery.bindValue(0, id);
                    invalidateQuery.exec();
                }
                invalidateQuery.prepare(QStringLiteral(
                    "UPDATE pending_review SET status='invalid_multiple_target', reviewed_at=CURRENT_TIMESTAMP WHERE id=?"));
                for (qlonglong id : multipleTargetIds) {
                    invalidateQuery.bindValue(0, id);
                    invalidateQuery.exec();
                }
                // 「スキップして次へ」で見送った例は、ステータスを変えず(pendingのまま)
                // このセッション中だけ除外する。
                QString skippedClause;
                if (!skippedPendingReviewIds_.isEmpty()) {
                    QStringList idStrs;
                    for (qlonglong id : skippedPendingReviewIds_) idStrs << QString::number(id);
                    skippedClause = QStringLiteral(" AND id NOT IN (%1)").arg(idStrs.join(u','));
                }
                // 起動直後など再生履歴がない状態では、通常のpendingが空でもheld_aiが
                // 残っていれば「対象の再生履歴がありません」で終了せず、保留確認を開く。
                // 現在の再生履歴がある場合は従来どおり、その場の誤読登録を優先する。
                if (!hasCurrentReportEntry && !pendingReviewContinuous_ && !reviewingHeld) {
                    int pendingCount = 0;
                    int heldCount = 0;
                    QSqlQuery initialPendingCount(db);
                    if (initialPendingCount.exec(QStringLiteral(
                            "SELECT COUNT(*) FROM pending_review WHERE status='pending'%1")
                                .arg(skippedClause)) && initialPendingCount.next()) {
                        pendingCount = initialPendingCount.value(0).toInt();
                    }
                    QSqlQuery initialHeldCount(db);
                    if (initialHeldCount.exec(QStringLiteral(
                            "SELECT COUNT(*) FROM pending_review WHERE status='held_ai'")) &&
                        initialHeldCount.next()) {
                        heldCount = initialHeldCount.value(0).toInt();
                    }
                    if (pendingCount == 0 && heldCount > 0) {
                        reviewingHeld = true;
                        pendingReviewHeldMode_ = true;
                    }
                }
                // 現在の再生履歴があれば、その誤読を優先する。起動直後など
                // 読み上げ前で再生履歴がない場合は、Ctrl+InsだけでFIFO最古を
                // 直接開き、溜まった自動収集例を確認できるようにする。
                // 現在分の登録後に連続確認で再入場した場合もFIFO最古を開く。
                if ((pendingReviewContinuous_ && !reopeningSameContext) || !hasCurrentReportEntry) {
                    // 辞書/ContextReadingDb/VocabularyDbの更新により、収集当時の誤読が
                    // 既に再現しなくなった例（対応済み）を自動で読み飛ばす。
                    // ctxDb/vocabDbはスキャン中使い回し、SQLite接続とオンメモリキャッシュの
                    // 再構築コストを1回分に抑える。件数上限は無限ループ防止の安全策。
                    ContextReadingDb ctxDb(ProfileManager::contextReadingDbPath());
                    VocabularyDb vocabDb(ProfileManager::vocabDbPath());
                    constexpr int kContextEvaluationVersion = 7;
                    QByteArray cacheFingerprint;
                    const QStringList cacheFiles = {
                        ProfileManager::contextReadingDbPath(),
                        ProfileManager::vocabDbPath(),
                        QDir(ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder)
                            .filePath(QStringLiteral("final/sys.dic"))
                    };
                    for (const QString& path : cacheFiles) {
                        const QFileInfo info(path);
                        cacheFingerprint += path.toUtf8();
                        cacheFingerprint += '|';
                        cacheFingerprint += QByteArray::number(info.size());
                        cacheFingerprint += '|';
                        cacheFingerprint += QByteArray::number(info.lastModified().toMSecsSinceEpoch());
                        cacheFingerprint += ';';
                    }
                    const QString cacheSignature = QString::fromLatin1(
                        QCryptographicHash::hash(cacheFingerprint, QCryptographicHash::Sha256).toHex());

                    // A context result is only valid for the dictionary fingerprint and
                    // evaluator version that produced it.  Merely ignoring an old cache row
                    // leaves auto-resolved/context-redundant samples outside the pending FIFO,
                    // so a recalculation would process only newly-added samples.  Restore those
                    // derived states before selecting the candidates to recalculate.
                    if (!pendingReviewContinuous_) {
                        // Apply all baseline changes accumulated during the previous review
                        // session in one batch.  Recalculating these dependencies after every
                        // registration interrupted the operator with a progress dialog.
                        db.transaction();
                        QSqlQuery deferredRecalc(db);
                        bool deferredOk = deferredRecalc.exec(QStringLiteral(
                            "UPDATE pending_review SET status='pending',reviewed_at=NULL "
                            "WHERE status='context_redundant' AND id IN ("
                            "SELECT d.pending_review_id FROM pending_review_context_decisions d "
                            "JOIN pending_review_deferred_recalc r "
                            "ON d.nearest_import_id=-r.reference_pending_id "
                            "WHERE d.auto_skipped=1)"));
                        deferredOk = deferredOk && deferredRecalc.exec(QStringLiteral(
                            "DELETE FROM pending_review_context_decisions WHERE EXISTS ("
                            "SELECT 1 FROM pending_review_deferred_recalc r "
                            "WHERE nearest_import_id=-r.reference_pending_id)"));
                        deferredOk = deferredOk && deferredRecalc.exec(QStringLiteral(
                            "DELETE FROM pending_review_deferred_recalc"));
                        if (deferredOk) db.commit(); else db.rollback();

                        QSqlQuery restoreStaleContextResults(db);
                        restoreStaleContextResults.prepare(QStringLiteral(
                            "UPDATE pending_review SET status='pending',reviewed_at=NULL "
                            "WHERE status IN ('auto_resolved','context_redundant') AND ("
                            "NOT EXISTS (SELECT 1 FROM pending_review_context_decisions d "
                            "WHERE d.pending_review_id=pending_review.id) OR EXISTS ("
                            "SELECT 1 FROM pending_review_context_decisions d "
                            "WHERE d.pending_review_id=pending_review.id AND ("
                            "d.cache_signature<>? OR d.cache_signature IS NULL OR d.evaluation_version<>?)))"));
                        restoreStaleContextResults.addBindValue(cacheSignature);
                        restoreStaleContextResults.addBindValue(kContextEvaluationVersion);
                        restoreStaleContextResults.exec();
                    }

                    // Reopening the menu must also use the persisted organizer result when
                    // every active row has a valid decision.  Previously only an already-open
                    // continuous review used this path, so closing and reopening needlessly
                    // walked the whole FIFO and rebuilt all outlier groups.
                    bool persistentCacheComplete = false;
                    if (!reviewingHeld) {
                        QSqlQuery cacheReady(db);
                        cacheReady.prepare(QStringLiteral(
                            "SELECT NOT EXISTS("
                            "SELECT 1 FROM pending_review p WHERE p.status='pending' AND NOT EXISTS("
                            "SELECT 1 FROM pending_review_context_decisions d "
                            "WHERE d.pending_review_id=p.id AND d.cache_signature=? "
                            "AND d.evaluation_version=? AND d.sample_json IS NOT NULL "
                            "AND d.sample_json<>''))"));
                        cacheReady.addBindValue(cacheSignature);
                        cacheReady.addBindValue(kContextEvaluationVersion);
                        if (cacheReady.exec() && cacheReady.next())
                            persistentCacheComplete = cacheReady.value(0).toInt() != 0;
                    }
                    // During one review session, newly collected rows are deliberately left
                    // for the next normal open.  Outside a session, use the cache only when it
                    // covers all pending rows.
                    // Opening a normal misread report must not start the expensive
                    // whole-pending-list organizer.  Reuse current cached decisions when
                    // available, then fall back to the ordinary FIFO query below.
                    constexpr bool kAutomaticMisreadOrganizerEnabled = false;
                    const bool canUseContinuousCache = !kAutomaticMisreadOrganizerEnabled
                        || pendingReviewContinuous_ || persistentCacheComplete;

                    if (canUseContinuousCache) {
                        // 初回整理で保存した優先度をそのまま使う。登録のたびに全件を
                        // 再走査すると、計算済みでもダイアログとプログレスが再生成される。
                        QString fastSkippedClause;
                        if (!skippedPendingReviewIds_.isEmpty()) {
                            QStringList ids;
                            for (qlonglong id : skippedPendingReviewIds_)
                                ids.append(QString::number(id));
                            fastSkippedClause = QStringLiteral(" AND p.id NOT IN (%1)").arg(ids.join(u','));
                        }
                        QSqlQuery nextQuery(db);
                        nextQuery.prepare(QStringLiteral(
                            "SELECT p.id,p.target_surface,p.previous_text,p.target_text,p.following_text,"
                            "p.observed_reading,p.line_number,p.chunk_id,d.same_reading_distance,"
                            "CASE WHEN d.reason LIKE 'first reference;%' THEN 1 ELSE 0 END,"
                            "(SELECT CASE WHEN COUNT(*)>0 THEN COUNT(*)-1 ELSE 0 END FROM pending_review_context_decisions d2 "
                            "WHERE d2.target_surface=d.target_surface AND d2.current_reading=d.current_reading),"
                            "d.baseline_outlier,d.other_outlier "
                            "FROM pending_review p "
                            "JOIN pending_review_context_decisions d ON d.pending_review_id=p.id "
                            "AND d.sample_json IS NOT NULL AND d.sample_json<>'' "
                            "AND d.cache_signature=? AND d.evaluation_version=? "
                            "WHERE p.status=?%1 "
                            "ORDER BY CASE WHEN d.baseline_outlier=1 THEN 0 WHEN d.other_outlier=1 THEN 1 ELSE 2 END, "
                            "COALESCE(d.outlier_score,0.0) DESC,COALESCE(d.same_reading_distance,100.0) DESC,p.id ASC LIMIT 1").arg(fastSkippedClause));
                        nextQuery.addBindValue(cacheSignature);
                        nextQuery.addBindValue(kContextEvaluationVersion);
                        nextQuery.addBindValue(reviewingHeld ? QStringLiteral("held_ai") : QStringLiteral("pending"));
                        if (nextQuery.exec() && nextQuery.next()) {
                            pendingReviewId = nextQuery.value(0).toLongLong();
                            pendingTargetSurface = nextQuery.value(1).toString();
                            reportPreviousEntry.originalText = nextQuery.value(2).toString();
                            reportCurrentEntry.originalText = nextQuery.value(3).toString();
                            reportNextEntry.originalText = nextQuery.value(4).toString();
                            pendingObservedReading = nextQuery.value(5).toString();
                            const int lineNumber = nextQuery.value(6).toInt();
                            reportPreviousEntry.lineNumber = reportPreviousEntry.originalText.isEmpty() ? -1 : lineNumber - 1;
                            reportCurrentEntry.rawOriginalText = reportCurrentEntry.originalText;
                            reportCurrentEntry.lineNumber = lineNumber;
                            reportCurrentEntry.chunkId = nextQuery.value(7).toUInt();
                            reportCurrentEntry.mecabKana = pendingObservedReading;
                            reportNextEntry.lineNumber = reportNextEntry.originalText.isEmpty() ? -1 : lineNumber + 1;
                            pendingDivergence = nextQuery.value(8).isNull() ? 100.0 : nextQuery.value(8).toDouble();
                            pendingIsReference = nextQuery.value(9).toInt() != 0;
                            pendingReferenceSupport = nextQuery.value(10).toInt();
                            pendingIsReferenceOutlier = nextQuery.value(11).toInt() != 0;
                            pendingIsOtherOutlier = nextQuery.value(12).toInt() != 0;
                        }
                        // A review can outlive the organizer snapshot (for example, samples
                        // collected while the dialog is open or a cache invalidation caused by
                        // a dictionary update).  In that case pending rows still exist, but the
                        // decision join above returns no row.  Do not fall through to playback
                        // history and report the misleading "no playback history" message.
                        // Continue in plain FIFO order; the next normal open will organize and
                        // prioritize these unevaluated rows in one batch.
                        if (pendingReviewId == 0) {
                            QSqlQuery uncachedNextQuery(db);
                            uncachedNextQuery.prepare(QStringLiteral(
                                "SELECT id,target_surface,previous_text,target_text,following_text,"
                                "observed_reading,line_number,chunk_id "
                                "FROM pending_review WHERE status=?%1 ORDER BY id ASC LIMIT 1")
                                    .arg(fastSkippedClause));
                            uncachedNextQuery.addBindValue(
                                reviewingHeld ? QStringLiteral("held_ai") : QStringLiteral("pending"));
                            if (uncachedNextQuery.exec() && uncachedNextQuery.next()) {
                                pendingReviewId = uncachedNextQuery.value(0).toLongLong();
                                pendingTargetSurface = uncachedNextQuery.value(1).toString();
                                reportPreviousEntry.originalText = uncachedNextQuery.value(2).toString();
                                reportCurrentEntry.originalText = uncachedNextQuery.value(3).toString();
                                reportNextEntry.originalText = uncachedNextQuery.value(4).toString();
                                pendingObservedReading = uncachedNextQuery.value(5).toString();
                                const int lineNumber = uncachedNextQuery.value(6).toInt();
                                reportPreviousEntry.lineNumber = reportPreviousEntry.originalText.isEmpty() ? -1 : lineNumber - 1;
                                reportCurrentEntry.rawOriginalText = reportCurrentEntry.originalText;
                                reportCurrentEntry.lineNumber = lineNumber;
                                reportCurrentEntry.chunkId = uncachedNextQuery.value(7).toUInt();
                                reportCurrentEntry.mecabKana = pendingObservedReading;
                                reportNextEntry.lineNumber = reportNextEntry.originalText.isEmpty() ? -1 : lineNumber + 1;
                            }
                        }
                    } else {
                    QList<qlonglong> pendingCandidateIds;
                    QSqlQuery candidateIdsQuery(db);
                    const QString reviewStatus = reviewingHeld
                        ? QStringLiteral("held_ai") : QStringLiteral("pending");
                    if (candidateIdsQuery.exec(QStringLiteral(
                            "SELECT id FROM pending_review WHERE status='%1'%2 ORDER BY id ASC")
                                .arg(reviewStatus, skippedClause))) {
                        while (candidateIdsQuery.next())
                            pendingCandidateIds.append(candidateIdsQuery.value(0).toLongLong());
                    }
                    QHash<QString, QVector<MisreadContextSample>> pendingReferences;
                    QHash<QString, QVector<MisreadContextSample>> allPendingSamples;
                    QHash<QString, qlonglong> firstReferenceIds;
                    QHash<qlonglong, QString> referenceSurfaces;
                    QHash<qlonglong, QString> referenceReadings;
                    QHash<qlonglong, double> referenceDivergences;
                    QHash<qlonglong, int> referenceSupportCounts;
                    double selectedDivergence = -1.0;
                    int processedCount = 0;
                    int autoResolvedCount = 0;
                    int autoSkippedCount = 0;
                    int reviewCandidateCount = 0;
                    int cachedCount = 0;
                    int calculationProgressCount = 0;
                    int lastReportedCalculationCount = -1;
                    InfoWindow* progressInfoWindow = mainWindow() ? mainWindow()->getInfoWindow() : nullptr;
                    const int totalCandidateCount = pendingCandidateIds.size();
                    int validCacheCount = 0;
                    QSqlQuery validCacheQuery(db);
                    validCacheQuery.prepare(QStringLiteral(
                        "SELECT COUNT(*) FROM pending_review p "
                        "JOIN pending_review_context_decisions d ON d.pending_review_id=p.id "
                        "WHERE p.status=? AND d.cache_signature=? AND d.evaluation_version=? "
                        "AND d.sample_json IS NOT NULL AND d.sample_json<>''"));
                    validCacheQuery.addBindValue(reviewStatus);
                    validCacheQuery.addBindValue(cacheSignature);
                    validCacheQuery.addBindValue(kContextEvaluationVersion);
                    if (validCacheQuery.exec() && validCacheQuery.next())
                        validCacheCount = validCacheQuery.value(0).toInt();
                    const int uncachedCandidateCount = qMax(0, totalCandidateCount - validCacheCount);
                    QProgressDialog progressDialog(
                        tr("誤読候補の乖離度を整理しています…"), tr("中止"),
                        0, uncachedCandidateCount, this);
                    progressDialog.setWindowTitle(tr("誤読整理"));
                    progressDialog.setWindowModality(Qt::WindowModal);
                    progressDialog.setMinimumDuration(uncachedCandidateCount > 0 ? 0 : 24 * 60 * 60 * 1000);
                    progressDialog.setAutoClose(false);
                    progressDialog.setAutoReset(false);
                    bool cancelRequested = false;
                    auto reportProgress = [&](bool force = false) {
                        if (uncachedCandidateCount == 0) return;
                        if (!force && (calculationProgressCount == lastReportedCalculationCount
                                || calculationProgressCount % 10 != 0)) return;
                        lastReportedCalculationCount = calculationProgressCount;
                        const QString progress = tr("誤読整理: %1 / %2（キャッシュ %3、自動解決 %4、重複スキップ %5、確認候補 %6）")
                            .arg(processedCount).arg(totalCandidateCount).arg(cachedCount)
                            .arg(autoResolvedCount).arg(autoSkippedCount).arg(reviewCandidateCount);
                        if (progressInfoWindow) progressInfoWindow->appendText(progress);
                        qInfo().noquote() << progress;
                        progressDialog.setValue(calculationProgressCount);
                        progressDialog.setLabelText(progress);
                        QApplication::processEvents(QEventLoop::AllEvents);
                        cancelRequested = progressDialog.wasCanceled();
                    };
                    reportProgress(true);
                    for (qlonglong queuedId : pendingCandidateIds) {
                        if (cancelRequested) break;
                        ++processedCount;
                        QSqlQuery q(db);
                        q.prepare(QStringLiteral(
                            "SELECT id,target_surface,previous_text,target_text,following_text,observed_reading,line_number,chunk_id "
                            "FROM pending_review WHERE id=? AND status=?"));
                        q.addBindValue(queuedId);
                        q.addBindValue(reviewStatus);
                        if (!q.exec() || !q.next()) {
                            break; // キューが空
                        }
                        const qlonglong candId = q.value(0).toLongLong();
                        const QString candTargetSurface = q.value(1).toString();
                        const QString candPrevText = q.value(2).toString();
                        const QString candCurText = q.value(3).toString();
                        const QString candNextText = q.value(4).toString();
                        const QString candObservedReading = q.value(5).toString();
                        const int candLineNumber = q.value(6).toInt();
                        const uint candChunkId = q.value(7).toUInt();
                        MisreadContextSample pendingSample;
                        double candidateDivergence = 100.0; // 基準なし・解析不能は優先確認
                        qlonglong nearestReferenceId = 0;
                        bool cachedDecision = false;
                        QString currentReading;
                        if (!reviewingHeld) {
                            QSqlQuery cacheQuery(db);
                            cacheQuery.prepare(QStringLiteral(
                                "SELECT current_reading,nearest_import_id,same_reading_distance,sample_json "
                                "FROM pending_review_context_decisions WHERE pending_review_id=? "
                                "AND cache_signature=? AND evaluation_version=? AND sample_json<>''"));
                            cacheQuery.addBindValue(candId);
                            cacheQuery.addBindValue(cacheSignature);
                            cacheQuery.addBindValue(kContextEvaluationVersion);
                            if (cacheQuery.exec() && cacheQuery.next()) {
                                currentReading = cacheQuery.value(0).toString();
                                nearestReferenceId = cacheQuery.value(1).toLongLong();
                                candidateDivergence = cacheQuery.value(2).toDouble();
                                pendingSample = deserializePendingContextSample(cacheQuery.value(3).toString());
                                // An unusable context sample is still a completed evaluation.
                                // It remains a human-review candidate, but must not be parsed
                                // again every time the report menu is opened.
                                cachedDecision = true;
                                ++cachedCount;
                            }
                        }
                        if (!reviewingHeld && !cachedDecision)
                            ++calculationProgressCount;

                        bool autoResolved = false;
                        if (!cachedDecision && !candObservedReading.isEmpty()) {
                            QStringList ctxTokens;
                            ctxTokens << candPrevText.split(u' ', Qt::SkipEmptyParts)
                                      << candCurText.split(u' ', Qt::SkipEmptyParts)
                                      << candNextText.split(u' ', Qt::SkipEmptyParts);
                            const QString contextText = ctxTokens.join(QString());
                            currentReading = computeCurrentPipelineReading(
                                ctxDb, vocabDb, contextText, candTargetSurface);
                            if (!currentReading.isEmpty() && currentReading != candObservedReading)
                                autoResolved = true;
                        }

                        if (!reviewingHeld && !cachedDecision && currentReading.isEmpty()) {
                            QSqlQuery rememberUnresolved(db);
                            rememberUnresolved.prepare(QStringLiteral(
                                "INSERT OR REPLACE INTO pending_review_context_decisions("
                                "pending_review_id,target_surface,current_reading,nearest_import_id,"
                                "same_reading_distance,other_reading_distance,auto_skipped,reason,calculated_at,"
                                "sample_json,cache_signature,evaluation_version,baseline_outlier,other_outlier,outlier_score) "
                                "VALUES(?,?,?,0,100.0,100.0,0,?,CURRENT_TIMESTAMP,?,?,?,0,0,0)"));
                            rememberUnresolved.addBindValue(candId);
                            rememberUnresolved.addBindValue(candTargetSurface);
                            rememberUnresolved.addBindValue(QString());
                            rememberUnresolved.addBindValue(QStringLiteral(
                                "current pipeline reading unavailable; human review required"));
                            rememberUnresolved.addBindValue(serializePendingContextSample(pendingSample));
                            rememberUnresolved.addBindValue(cacheSignature);
                            rememberUnresolved.addBindValue(kContextEvaluationVersion);
                            rememberUnresolved.exec();
                        }

                        if (autoResolved && !reviewingHeld) {
                            QSqlQuery resolveQuery(db);
                            resolveQuery.prepare(QStringLiteral(
                                "UPDATE pending_review SET status='auto_resolved', reviewed_at=CURRENT_TIMESTAMP WHERE id=?"));
                            resolveQuery.bindValue(0, candId);
                            resolveQuery.exec();
                            const QString corpusBlock = autoCorpusBlockForReading(
                                candCurText, candTargetSurface, currentReading);
                            if (!corpusBlock.isEmpty())
                                autoConfirmedCorpusBlocks.append(
                                    {candTargetSurface, currentReading, corpusBlock});
                            ++autoResolvedCount;
                            reportProgress();
                            continue; // 次の候補へ
                        }

                        // 同じ表記でも読みが異なれば別の基準群にする。
                        // 例: 色/イロ と 色/ショクは、それぞれ初出1文を基準に持つ。
                        const QString referenceGroupKey = candTargetSurface + QChar(0x001f) + currentReading;
                        const bool isFirstForSurface = !pendingReferences.contains(referenceGroupKey);

                        // 語彙の初出は基準文として残す。同じ語彙の後続例だけを、
                        // 基準文と十分近く、かつ別読みから離れている場合に自動スキップする。
                        if (!cachedDecision && !reviewingHeld && !currentReading.isEmpty()) {
                            QStringList similarityTokens;
                            similarityTokens << candPrevText.split(u' ', Qt::SkipEmptyParts)
                                             << candCurText.split(u' ', Qt::SkipEmptyParts)
                                             << candNextText.split(u' ', Qt::SkipEmptyParts);
                            const MisreadContextDecision contextDecision = evaluatePendingContextSimilarity(
                                db, similarityTokens.join(QString()), candTargetSurface, currentReading,
                                pendingReferences.value(referenceGroupKey), &pendingSample);
                            candidateDivergence = isFirstForSurface ? 0.0 : contextDecision.sameReadingDistance;
                            nearestReferenceId = isFirstForSurface ? 0 : contextDecision.nearestImportId;
                            const bool allowAutoSkip = !isFirstForSurface && contextDecision.allowAutoSkip;
                            QSqlQuery audit(db);
                            audit.prepare(QStringLiteral(
                                "INSERT OR REPLACE INTO pending_review_context_decisions("
                                "pending_review_id,target_surface,current_reading,nearest_import_id,"
                                "same_reading_distance,other_reading_distance,auto_skipped,reason,calculated_at,"
                                "sample_json,cache_signature,evaluation_version) "
                                "VALUES(?,?,?,?,?,?,?,?,CURRENT_TIMESTAMP,?,?,?)"));
                            audit.addBindValue(candId);
                            audit.addBindValue(candTargetSurface);
                            audit.addBindValue(currentReading);
                            audit.addBindValue(nearestReferenceId);
                            audit.addBindValue(candidateDivergence);
                            audit.addBindValue(contextDecision.otherReadingDistance);
                            audit.addBindValue(allowAutoSkip ? 1 : 0);
                            audit.addBindValue(isFirstForSurface
                                ? QStringLiteral("first reference; ") + contextDecision.reason
                                : contextDecision.reason);
                            audit.addBindValue(serializePendingContextSample(pendingSample));
                            audit.addBindValue(cacheSignature);
                            audit.addBindValue(kContextEvaluationVersion);
                            audit.exec();
                            if (allowAutoSkip) {
                                QSqlQuery skipQuery(db);
                                skipQuery.prepare(QStringLiteral(
                                    "UPDATE pending_review SET status='context_redundant', reviewed_at=CURRENT_TIMESTAMP WHERE id=?"));
                                skipQuery.bindValue(0, candId);
                                skipQuery.exec();
                                ++autoSkippedCount;
                                reportProgress();
                                continue;
                            }
                        }

                        if (nearestReferenceId < 0 && candidateDivergence < 30.0)
                            ++referenceSupportCounts[-nearestReferenceId];

                        if (!reviewingHeld && pendingSample.targetIndex >= 0 && !pendingSample.reading.isEmpty()) {
                            MisreadContextSample groupedSample = pendingSample;
                            groupedSample.importId = -candId;
                            allPendingSamples[referenceGroupKey]
                                .append(groupedSample);
                        }

                        if (!reviewingHeld && isFirstForSurface
                                && pendingSample.targetIndex >= 0 && !pendingSample.reading.isEmpty()) {
                            // 未確認例から基準にするのは語彙ごとの初出1文だけ。
                            // 後続文を追加すると、比較対象が連鎖して基準が増殖してしまう。
                            // 負数で、確認済み imports のIDと暫定基準の pending IDを区別する。
                            pendingSample.importId = -candId;
                            pendingReferences[referenceGroupKey].append(pendingSample);
                            referenceSurfaces.insert(candId, candTargetSurface);
                            referenceReadings.insert(candId, pendingSample.reading);
                            referenceDivergences.insert(candId, candidateDivergence);
                            firstReferenceIds.insert(referenceGroupKey, candId);
                        } else if (!reviewingHeld && isFirstForSurface) {
                            pendingReferences.insert(referenceGroupKey, {});
                        }

                        if (pendingReviewId == 0 || (!reviewingHeld && candidateDivergence > selectedDivergence)) {
                            pendingReviewId = candId;
                            selectedDivergence = candidateDivergence;
                            pendingDivergence = candidateDivergence;
                            pendingTargetSurface = candTargetSurface;
                            reportPreviousEntry.originalText = candPrevText;
                            reportPreviousEntry.lineNumber = candPrevText.isEmpty() ? -1 : candLineNumber - 1;
                            reportCurrentEntry.originalText = candCurText;
                            reportCurrentEntry.rawOriginalText = reportCurrentEntry.originalText;
                            reportCurrentEntry.lineNumber = candLineNumber;
                            reportCurrentEntry.chunkId = candChunkId;
                            pendingObservedReading = candObservedReading;
                            reportCurrentEntry.mecabKana = pendingObservedReading;
                            reportNextEntry.originalText = candNextText;
                            reportNextEntry.lineNumber = candNextText.isEmpty() ? -1 : candLineNumber + 1;
                            if (reviewingHeld) break;
                        }
                        ++reviewCandidateCount;
                        reportProgress();
                    }

                    // 初出基準だけが孤立し、同じ推定読みの別クラスタに近似例が複数集まる場合、
                    // 基準の読み違いが後続へ広く影響するため、通常の高乖離候補より先に確認する。
                    qlonglong outlierReferenceId = 0;
                    double outlierPriority = -1.0;
                    int outlierSupport = 0;
                    QSqlQuery resetOutlierFlags(db);
                    resetOutlierFlags.exec(QStringLiteral(
                        "UPDATE pending_review_context_decisions SET baseline_outlier=0 "
                        "WHERE pending_review_id IN (SELECT id FROM pending_review WHERE status='pending')"));
                    for (auto firstIt = firstReferenceIds.cbegin(); firstIt != firstReferenceIds.cend(); ++firstIt) {
                        const qlonglong firstId = firstIt.value();
                        const auto samples = allPendingSamples.value(firstIt.key());
                        if (samples.size() < 2) continue;
                        int baselineIndex = -1;
                        for (int i = 0; i < samples.size(); ++i) {
                            if (samples[i].importId == -firstId) { baselineIndex = i; break; }
                        }
                        if (baselineIndex < 0) continue;

                        double baselineSum = 0.0;
                        for (int i = 0; i < samples.size(); ++i) {
                            if (i != baselineIndex)
                                baselineSum += MisreadContextEvaluator::contextDistance(
                                    samples[baselineIndex], samples[i]);
                        }
                        const double baselineMean = baselineSum / (samples.size() - 1);
                        referenceSupportCounts[firstId] = samples.size() - 1;
                        // A baseline's distance to itself is always zero and is not useful
                        // to the reviewer.  Store its mean distance from all other samples
                        // of the same surface/reading instead.
                        QSqlQuery storeBaselineMean(db);
                        storeBaselineMean.prepare(QStringLiteral(
                            "UPDATE pending_review_context_decisions "
                            "SET same_reading_distance=? WHERE pending_review_id=?"));
                        storeBaselineMean.addBindValue(baselineMean);
                        storeBaselineMean.addBindValue(firstId);
                        storeBaselineMean.exec();
                        referenceDivergences.insert(firstId, baselineMean);

                        // Two samples provide a useful displayed mean, but not enough peers
                        // to decide statistically that the baseline itself is an outlier.
                        if (samples.size() < 3) continue;

                        QVector<double> peerDistances;
                        for (int i = 0; i < samples.size(); ++i) {
                            if (i == baselineIndex) continue;
                            for (int j = i + 1; j < samples.size(); ++j) {
                                if (j == baselineIndex) continue;
                                peerDistances.append(
                                    MisreadContextEvaluator::contextDistance(samples[i], samples[j]));
                            }
                        }
                        if (peerDistances.isEmpty()) continue;
                        double peerMean = 0.0;
                        for (double d : peerDistances) peerMean += d;
                        peerMean /= peerDistances.size();
                        double variance = 0.0;
                        for (double d : peerDistances) variance += (d - peerMean) * (d - peerMean);
                        variance /= peerDistances.size();
                        const double deviation = std::sqrt(variance);
                        const double excess = baselineMean - peerMean;
                        const double threshold = qMax(15.0, deviation * 1.5);
                        if (excess < threshold) continue;
                        QSqlQuery markOutlierFlag(db);
                        markOutlierFlag.prepare(QStringLiteral(
                            "UPDATE pending_review_context_decisions SET baseline_outlier=1 "
                            "WHERE pending_review_id=?"));
                        markOutlierFlag.addBindValue(firstId);
                        markOutlierFlag.exec();
                        const double zScore = excess / qMax(5.0, deviation);
                        const double priority = 1000.0 + zScore * 100.0 + samples.size();
                        if (priority > outlierPriority) {
                            outlierPriority = priority;
                            outlierReferenceId = firstId;
                            outlierSupport = samples.size() - 1;
                        }
                    }

                    // A non-baseline sample is an outlier only when another reading is
                    // materially closer.  Its distance within the same-reading group is
                    // normalized with median/MAD so that ordinary high-distance contexts do
                    // not make every dependent sample an "other outlier".
                    QSqlQuery resetOtherOutlierFlags(db);
                    resetOtherOutlierFlags.exec(QStringLiteral(
                        "UPDATE pending_review_context_decisions SET other_outlier=0,outlier_score=0 "
                        "WHERE pending_review_id IN (SELECT id FROM pending_review WHERE status='pending')"));
                    struct OtherOutlierRow {
                        qlonglong id = 0;
                        double sameDistance = 100.0;
                        double otherDistance = 100.0;
                    };
                    QHash<QString, QVector<OtherOutlierRow>> otherOutlierGroups;
                    QSqlQuery otherOutlierSource(db);
                    if (otherOutlierSource.exec(QStringLiteral(
                            "SELECT d.pending_review_id,d.target_surface,d.current_reading,"
                            "d.same_reading_distance,d.other_reading_distance "
                            "FROM pending_review_context_decisions d JOIN pending_review p "
                            "ON p.id=d.pending_review_id WHERE p.status='pending' "
                            "AND d.nearest_import_id<>0 AND d.baseline_outlier=0"))) {
                        while (otherOutlierSource.next()) {
                            const QString key = otherOutlierSource.value(1).toString()
                                + QChar(0x001f) + otherOutlierSource.value(2).toString();
                            OtherOutlierRow row;
                            row.id = otherOutlierSource.value(0).toLongLong();
                            row.sameDistance = otherOutlierSource.value(3).toDouble();
                            row.otherDistance = otherOutlierSource.value(4).isNull()
                                ? 100.0 : otherOutlierSource.value(4).toDouble();
                            otherOutlierGroups[key].append(row);
                        }
                    }
                    auto medianOf = [](QVector<double> values) {
                        if (values.isEmpty()) return 0.0;
                        std::sort(values.begin(), values.end());
                        const int middle = values.size() / 2;
                        return (values.size() & 1) ? values[middle]
                            : (values[middle - 1] + values[middle]) / 2.0;
                    };
                    for (auto groupIt = otherOutlierGroups.cbegin();
                         groupIt != otherOutlierGroups.cend(); ++groupIt) {
                        QVector<double> distances;
                        distances.reserve(groupIt.value().size());
                        for (const OtherOutlierRow& row : groupIt.value())
                            distances.append(row.sameDistance);
                        const double median = medianOf(distances);
                        QVector<double> deviations;
                        deviations.reserve(distances.size());
                        for (double distance : distances)
                            deviations.append(std::abs(distance - median));
                        const double robustScale = qMax(5.0, 1.4826 * medianOf(deviations));
                        for (const OtherOutlierRow& row : groupIt.value()) {
                            if (row.otherDistance >= 99.999) continue; // no usable alternate-reading cluster
                            const double margin = row.sameDistance - row.otherDistance;
                            const double robustZ = (row.sameDistance - median) / robustScale;
                            const double score = margin + 5.0 * qMax(0.0, robustZ);
                            if (margin < 10.0 || score < 18.0) continue;
                            QSqlQuery markOtherOutlier(db);
                            markOtherOutlier.prepare(QStringLiteral(
                                "UPDATE pending_review_context_decisions "
                                "SET other_outlier=1,outlier_score=? WHERE pending_review_id=?"));
                            markOtherOutlier.addBindValue(score);
                            markOtherOutlier.addBindValue(row.id);
                            markOtherOutlier.exec();
                        }
                    }
                    if (!reviewingHeld && outlierReferenceId > 0) {
                        QSqlQuery outlierQuery(db);
                        outlierQuery.prepare(QStringLiteral(
                            "SELECT id,target_surface,previous_text,target_text,following_text,observed_reading,line_number,chunk_id "
                            "FROM pending_review WHERE id=? AND status='pending'"));
                        outlierQuery.addBindValue(outlierReferenceId);
                        if (outlierQuery.exec() && outlierQuery.next()) {
                            pendingReviewId = outlierQuery.value(0).toLongLong();
                            pendingIsReferenceOutlier = true;
                            pendingDivergence = referenceDivergences.value(outlierReferenceId, 100.0);
                            pendingTargetSurface = outlierQuery.value(1).toString();
                            reportPreviousEntry.originalText = outlierQuery.value(2).toString();
                            reportCurrentEntry.originalText = outlierQuery.value(3).toString();
                            reportNextEntry.originalText = outlierQuery.value(4).toString();
                            pendingObservedReading = outlierQuery.value(5).toString();
                            const int lineNumber = outlierQuery.value(6).toInt();
                            reportPreviousEntry.lineNumber = reportPreviousEntry.originalText.isEmpty() ? -1 : lineNumber - 1;
                            reportCurrentEntry.rawOriginalText = reportCurrentEntry.originalText;
                            reportCurrentEntry.lineNumber = lineNumber;
                            reportCurrentEntry.chunkId = outlierQuery.value(7).toUInt();
                            reportCurrentEntry.mecabKana = pendingObservedReading;
                            reportNextEntry.lineNumber = reportNextEntry.originalText.isEmpty() ? -1 : lineNumber + 1;
                            QSqlQuery markOutlier(db);
                            markOutlier.prepare(QStringLiteral(
                                "UPDATE pending_review_context_decisions "
                                "SET baseline_outlier=1,reason=COALESCE(reason,'')||? WHERE pending_review_id=?"));
                            markOutlier.addBindValue(QStringLiteral("; baseline outlier support=%1").arg(outlierSupport));
                            markOutlier.addBindValue(outlierReferenceId);
                            markOutlier.exec();
                        }
                    }
                    if (!reviewingHeld && outlierReferenceId == 0) {
                        QSqlQuery otherOutlierQuery(db);
                        otherOutlierQuery.prepare(QStringLiteral(
                            "SELECT p.id,p.target_surface,p.previous_text,p.target_text,p.following_text,"
                            "p.observed_reading,p.line_number,p.chunk_id,d.same_reading_distance "
                            "FROM pending_review p JOIN pending_review_context_decisions d "
                            "ON d.pending_review_id=p.id WHERE p.status='pending' AND d.other_outlier=1 "
                            "ORDER BY d.outlier_score DESC,p.id ASC LIMIT 1"));
                        if (otherOutlierQuery.exec() && otherOutlierQuery.next()) {
                            pendingReviewId = otherOutlierQuery.value(0).toLongLong();
                            pendingIsOtherOutlier = true;
                            pendingDivergence = otherOutlierQuery.value(8).toDouble();
                            pendingTargetSurface = otherOutlierQuery.value(1).toString();
                            reportPreviousEntry.originalText = otherOutlierQuery.value(2).toString();
                            reportCurrentEntry.originalText = otherOutlierQuery.value(3).toString();
                            reportNextEntry.originalText = otherOutlierQuery.value(4).toString();
                            pendingObservedReading = otherOutlierQuery.value(5).toString();
                            const int lineNumber = otherOutlierQuery.value(6).toInt();
                            reportPreviousEntry.lineNumber = reportPreviousEntry.originalText.isEmpty() ? -1 : lineNumber - 1;
                            reportCurrentEntry.rawOriginalText = reportCurrentEntry.originalText;
                            reportCurrentEntry.lineNumber = lineNumber;
                            reportCurrentEntry.chunkId = otherOutlierQuery.value(7).toUInt();
                            reportCurrentEntry.mecabKana = pendingObservedReading;
                            reportNextEntry.lineNumber = reportNextEntry.originalText.isEmpty() ? -1 : lineNumber + 1;
                        }
                    }
                    if (!reviewingHeld && pendingReviewId > 0) {
                        pendingIsReference = referenceSurfaces.contains(pendingReviewId);
                        pendingReferenceSupport = referenceSupportCounts.value(pendingReviewId);
                        if (pendingIsReferenceOutlier)
                            pendingReferenceSupport = outlierSupport;
                    }
                    reportProgress(true);
                    if (cancelRequested) {
                        const QString stopped = tr("誤読整理を中止しました。保存済み %1 / %2 件から次回再開します。")
                            .arg(processedCount).arg(totalCandidateCount);
                        if (progressInfoWindow) progressInfoWindow->appendText(stopped);
                        qInfo().noquote() << stopped;
                    }
                    progressDialog.close();
                    }
                }
                // 未確認残数は上記の自動解消スキャン後の値を数える（対応済み分を含めない）。
                QSqlQuery countQuery(db);
                const QString activeStatus = reviewingHeld
                    ? QStringLiteral("held_ai") : QStringLiteral("pending");
                if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM pending_review WHERE status='%1'%2")
                                        .arg(activeStatus, skippedClause)) &&
                    countQuery.next()) {
                    pendingCountAtOpen = countQuery.value(0).toInt();
                    pendingQueueAvailable = pendingCountAtOpen > 0;
                }
                QSqlQuery heldCountQuery(db);
                if (heldCountQuery.exec(QStringLiteral(
                        "SELECT COUNT(*) FROM pending_review WHERE status='held_ai'")) && heldCountQuery.next())
                    heldCountAtOpen = heldCountQuery.value(0).toInt();
                if (!reviewingHeld) {
                    QSqlQuery outlierCountQuery(db);
                    outlierCountQuery.prepare(QStringLiteral(
                        "SELECT "
                        "SUM(CASE WHEN d.baseline_outlier=1 THEN 1 ELSE 0 END),"
                        "SUM(CASE WHEN d.other_outlier=1 THEN 1 ELSE 0 END) "
                        "FROM pending_review p JOIN pending_review_context_decisions d "
                        "ON d.pending_review_id=p.id WHERE p.status='pending'"));
                    if (outlierCountQuery.exec() && outlierCountQuery.next()) {
                        baselineOutlierCountAtOpen = outlierCountQuery.value(0).toInt();
                        otherOutlierCountAtOpen = outlierCountQuery.value(1).toInt();
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
    }
    appendConfirmedAutoCorpus(autoConfirmedCorpusBlocks);
    if (pendingReviewContinuous_ && !pendingQueueAvailable) {
        pendingReviewContinuous_ = false;
        QMessageBox::information(this, tr("自動収集FIFO"),
            reviewingHeld ? tr("保留例の確認が完了しました。") : tr("未確認例の確認が完了しました。"));
        pendingReviewHeldMode_ = false;
        return;
    }

    // 再生履歴から外れた古い行・未再生行をクリックした場合、対象語彙だけは現在の
    // 選択から取得できても playbackHistory.current() は以前のチャンクを指したままになる。
    // 現在履歴に対象語彙が含まれなければ、実際の選択行を現行辞書で再解析する。
    if (pendingReviewId == 0 && !reopeningSameContext && !misreadTargetSurface_.isEmpty() &&
        selectionStartLine >= 0 && selectionStartLine < totalLines()) {
        QString historyPlain = reportCurrentEntry.originalText;
        historyPlain.remove(u' ');
        QString historyRaw = reportCurrentEntry.rawOriginalText;
        historyRaw.remove(u' ');
        if (!historyPlain.contains(misreadTargetSurface_) &&
            !historyRaw.contains(misreadTargetSurface_)) {
            reportPreviousEntry = entryFromPhysicalLine(selectionStartLine - 1);
            reportCurrentEntry = entryFromPhysicalLine(selectionStartLine);
            reportNextEntry = entryFromPhysicalLine(selectionStartLine + 1);
            selectionLineFallback = reportCurrentEntry.isValid() &&
                                    !reportCurrentEntry.originalText.isEmpty();
            qDebug() << "[MisreadReport] playback history mismatch; use selected physical line"
                     << selectionStartLine << reportCurrentEntry.originalText;
        }
    }

    // ★ カーソル上下で選んだ「その1文（反転表示中のチャンク）」だけを対象にする。
    // 以前はcurrentLineChunks()で同一lineNumber（＝改行を含まない1段落全体）の
    // 全チャンクをまとめて対象にしていたため、段落内に複数文がある場合に
    // 無関係な文まで大量にレポートへ混入していた（反転部分だけが欲しいのに
    // 段落全体が出力される不具合）。現在は反転選択中の1チャンクのみを対象とする。
    QList<PlaybackHistoryEntry> chunks;
    {
        const PlaybackHistoryEntry cur = reportCurrentEntry;
        if (cur.isValid() && !cur.originalText.isEmpty()) chunks << cur;
    }
    bool hasText = false;
    for (const auto& c : chunks) {
        if (!c.originalText.isEmpty()) { hasText = true; break; }
    }
    if (chunks.isEmpty() || !hasText) {
        // Opening the FIFO again after every pending item has been reviewed is not
        // a playback-history error.  Report the actual queue state instead.
        if (pendingReviewId == 0 && pendingCountAtOpen == 0 && heldCountAtOpen == 0) {
            pendingReviewContinuous_ = false;
            pendingReviewHeldMode_ = false;
            QMessageBox::information(this, tr("誤読レポート"),
                                     tr("未確認例はありません。"));
            return;
        }
        QMessageBox::information(this, tr("誤読レポート"), tr("対象の再生履歴がありません。"));
        return;
    }

    // 以前は「漢字を1文字も含まない場合は誤操作とみなし警告音のみ」という判定を
    // 行っていたが、これは固有名詞・カタカナ語・記号読み・数字読みなど漢字を
    // 含まない正当な誤読（例:「ボーゼス」の読み違い、記号「～」の読み違い等）まで
    // 一律ブロックしてしまい、しかも判定に使うoriginalText/rawOriginalText/
    // getSelectedText()のいずれかが空になるケース（32文字超過チャンク分割等）が
    // 複数あり誤爆が繰り返し発生していた。そのため漢字の有無では判定せず、
    // 対象テキストが実質空（空白文字のみ）かどうかだけをチェックする方式に変更する
    // （chunksは既にplaybackHistory.current()由来で内容が検証済みのため、
    // 反転位置ズレによる無関係な断片が紛れ込む余地は元々小さい）。
    {
        bool hasContent = false;
        for (const auto& c : chunks) {
            const QString& t = !c.rawOriginalText.isEmpty() ? c.rawOriginalText : c.originalText;
            if (!t.trimmed().isEmpty()) { hasContent = true; break; }
        }
        if (!hasContent && !getSelectedText().trimmed().isEmpty()) {
            hasContent = true;
        }
        if (!hasContent) {
            QApplication::beep();
            return;
        }
    }

    InfoWindow* iw = mainWindow() ? mainWindow()->getInfoWindow() : nullptr;
    if (!iw) {
        qWarning() << "[MisreadReport] InfoWindowが取得できません";
        return;
    }

    const QStringList logLines = iw->readingLogPlainText().split('\n');

    // headerIdx行から始まる【読み】ブロック（以降の "  "インデント行群）を抜き出す
    auto extractBlockAt = [&](int headerIdx) -> QStringList {
        QStringList block;
        if (headerIdx < 0) return block;
        block << logLines[headerIdx];
        int i = headerIdx + 1;
        while (i < logLines.size() && logLines[i].startsWith("  ")) {
            block << logLines[i];
            ++i;
        }
        return block;
    };

    // チャンクごとに個別の【読み】行をログ末尾側から検索し、見つかったブロックを順に連結する
    // （見つからないチャンクがあってもスキップして続行）
    QStringList currentBlock;
    int firstFoundIdx = -1;
    int lastFoundEndIdx = -1;  // currentBlock末尾のlogLines上のインデックス（次の文の検索起点用）
    for (const auto& c : chunks) {
        if (c.originalText.isEmpty()) continue;
        const QString header = QStringLiteral("【読み】") + c.originalText;
        int foundIdx = -1;
        for (int i = logLines.size() - 1; i >= 0; --i) {
            if (logLines[i] == header) { foundIdx = i; break; }
        }
        if (foundIdx < 0) continue;
        if (firstFoundIdx < 0) firstFoundIdx = foundIdx;
        const QStringList block = extractBlockAt(foundIdx);
        currentBlock += block;
        lastFoundEndIdx = foundIdx + block.size() - 1;
        // 数字読み変換で原文が書き換わっている場合、変換前の原文も併記する
        // （イチフン/イチヒキ/ゴジュー等、KanaConverterのプリ変換が原因の誤読を
        //   後から調査する際、変換前の生テキストが分からないと原因追跡できないため）
        if (!c.rawOriginalText.isEmpty() && c.rawOriginalText != c.originalText) {
            currentBlock << (QStringLiteral("  変換前原文: ") + c.rawOriginalText);
        }
    }
    if (currentBlock.isEmpty() && selectionLineFallback && reportCurrentEntry.isValid()) {
        currentBlock << (QStringLiteral("【読み】") + reportCurrentEntry.originalText);
        currentBlock << QStringLiteral("  選択行から再解析（再生時ログなし）");
        firstFoundIdx = 0;
        lastFoundEndIdx = logLines.size();
    }
    if ((pendingReviewId > 0 || reopeningSameContext) && currentBlock.isEmpty()) {
        currentBlock << (QStringLiteral("【読み】") + reportCurrentEntry.originalText);
        if (!pendingObservedReading.isEmpty())
            currentBlock << (QStringLiteral("  自動収集時の対象読み: ") + pendingObservedReading);
        firstFoundIdx = 0;
        lastFoundEndIdx = 0;
    }
    if (currentBlock.isEmpty()) {
        QMessageBox::warning(this, tr("誤読レポート"),
            tr("infoウィンドウのログから該当文が見つかりませんでした。\n"
               "（ログがクリアされたか、表示範囲外の可能性があります）"));
        return;
    }

    // 直前の【読み】ブロック（前の文）があれば併せて取得
    // （誤読語彙が反転部分の先頭付近にある場合、原因が前の文との接続にあるケースがあるため）
    QStringList prevBlock;
    for (int i = firstFoundIdx - 1; i >= 0; --i) {
        if (logLines[i].startsWith(QStringLiteral("【読み】"))) {
            prevBlock = extractBlockAt(i);
            break;
        }
    }
    {
        const PlaybackHistoryEntry prevEntry = reportPreviousEntry;
        if (!prevBlock.isEmpty() && prevEntry.isValid() &&
            !prevEntry.rawOriginalText.isEmpty() && prevEntry.rawOriginalText != prevEntry.originalText) {
            prevBlock << (QStringLiteral("  変換前原文: ") + prevEntry.rawOriginalText);
        }
    }
    if ((pendingReviewId > 0 || reopeningSameContext || selectionLineFallback) &&
        prevBlock.isEmpty() && reportPreviousEntry.isValid())
        prevBlock << (QStringLiteral("【読み】") + reportPreviousEntry.originalText);

    // 直後の【読み】ブロック（次の文）があれば併せて取得
    // （誤読語彙が反転部分の末尾付近にある場合、原因が次の文との接続にあるケースがあるため。
    //   コメント欄は自由記述で正解読みと必ずしも一致しないため、誤読語彙が反転部分の
    //   どちら側にあるかをコード側で正確に判定できない。前後どちらの可能性にも
    //   対応できるよう、前後の文を両方併記する）
    QStringList nextBlock;
    for (int i = lastFoundEndIdx + 1; i < logLines.size(); ++i) {
        if (logLines[i].startsWith(QStringLiteral("【読み】"))) {
            nextBlock = extractBlockAt(i);
            break;
        }
    }
    {
        const PlaybackHistoryEntry nextEntry = reportNextEntry;
        if (!nextBlock.isEmpty() && nextEntry.isValid() &&
            !nextEntry.rawOriginalText.isEmpty() && nextEntry.rawOriginalText != nextEntry.originalText) {
            nextBlock << (QStringLiteral("  変換前原文: ") + nextEntry.rawOriginalText);
        }
    }
    if ((pendingReviewId > 0 || reopeningSameContext || selectionLineFallback) &&
        nextBlock.isEmpty() && reportNextEntry.isValid())
        nextBlock << (QStringLiteral("【読み】") + reportNextEntry.originalText);

    // 何が誤読だったかのコメントを任意入力（後で見返す際の手掛かり用）
    // ＋ ブックマーク追加チェックボックス（まとめて報告して後で見返せなくなる問題への対処）
    QString comment;
    QString correctReading;
    QString targetSurface;
    QString learningContext;
    int contextWordCount = 8;
    int requestedNBest = 10;
    QVector<WakatiCorrectionWidget::NBestCandidate> nbestCandidates;
    QVector<int> nbestOriginalRanks;
    QVector<bool> correctCandidates;
    bool addBookmarkChecked = false;
    bool confirmedCorrect = false;
    bool dbCorrectionWrong = false;
    bool continuePendingAfterCurrent = pendingCountAtOpen > 0;
    bool registerAnotherTargetRequested = false;
    QString labelSource = pendingReviewId > 0 ? QStringLiteral("corrected_nbest")
                                              : QStringLiteral("manual_misread");
    {
        QDialog dlg(this);
        dlg.setWindowTitle(tr("誤読レポート / N-best正解登録"));
        // Keep the dense N-best review readable during long confirmation sessions
        // without changing the font size of the main reader window.
        QFont reportFont = dlg.font();
        if (reportFont.pointSizeF() > 0.0)
            reportFont.setPointSizeF(reportFont.pointSizeF() + 1.0);
        else
            reportFont.setPixelSize(qMax(1, reportFont.pixelSize() + 2));
        dlg.setFont(reportFont);
        dlg.resize(980, 680);
        QVBoxLayout* layout = new QVBoxLayout(&dlg);

        QLabel* fifoCountLabel = new QLabel(
            pendingReviewId > 0
                ? (reviewingHeld
                    ? tr("保留分を確認中（この例を含めて残り %1 件）").arg(pendingCountAtOpen)
                    : tr("自動収集FIFOを確認中（この例を含めて残り %1 件／基準文の外れ候補 %2 件／その他の外れ候補 %3 件／保留 %4 件）")
                          .arg(pendingCountAtOpen).arg(baselineOutlierCountAtOpen)
                          .arg(otherOutlierCountAtOpen).arg(heldCountAtOpen))
                : tr("未確認の自動収集例: %1 件（現在の誤読登録後に続けて確認します）")
                      .arg(pendingCountAtOpen),
            &dlg);
        fifoCountLabel->setStyleSheet(QStringLiteral("font-weight: bold; color: #cc6600;"));
        fifoCountLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(fifoCountLabel);

        if (pendingReviewId > 0 && !reviewingHeld) {
            QString priorityText;
            if (pendingIsReferenceOutlier) {
                priorityText = tr("【最優先・基準文外れ値候補】この暫定基準文だけが離れています。同じ読みの他サンプル %1 件／他サンプルからの平均距離 %2")
                    .arg(pendingReferenceSupport).arg(pendingDivergence, 0, 'f', 2);
            } else if (pendingIsOtherOutlier) {
                priorityText = tr("【その他の外れ値候補】同じ読みの集団より、別読みの文例に近い候補です。乖離度 %1")
                    .arg(pendingDivergence, 0, 'f', 2);
            } else if (pendingIsReference) {
                priorityText = tr("【暫定基準文】後続判定の基準です。同じ読みの他サンプル %1 件／他サンプルからの平均距離 %2")
                    .arg(pendingReferenceSupport).arg(pendingDivergence, 0, 'f', 2);
            } else {
                priorityText = tr("【高乖離優先候補】基準文からの乖離度 %1")
                    .arg(pendingDivergence, 0, 'f', 2);
            }
            if (!pendingObservedReading.isEmpty())
                priorityText += tr("／読み %1").arg(pendingObservedReading);
            QLabel* priorityLabel = new QLabel(priorityText, &dlg);
            priorityLabel->setWordWrap(true);
            priorityLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
            priorityLabel->setStyleSheet(pendingIsReferenceOutlier
                ? QStringLiteral("font-weight: bold; color: #cc0000;")
                : pendingIsOtherOutlier
                    ? QStringLiteral("font-weight: bold; color: #cc6600;")
                    : QStringLiteral("font-weight: bold; color: #0066aa;"));
            layout->addWidget(priorityLabel);
        }

        QHBoxLayout* settingsRow = new QHBoxLayout();
        settingsRow->addWidget(new QLabel(tr("対象語彙:"), &dlg));
        QComboBox* targetCombo = new QComboBox(&dlg);
        targetCombo->setEditable(true);
        const PlaybackHistoryEntry currentEntry = reportCurrentEntry;
        const QStringList currentTokens = currentEntry.originalText.split(u' ', Qt::SkipEmptyParts);
        targetCombo->addItems(currentTokens);
        // MeCab may split a compound shown without separators in the source into
        // adjacent one-character tokens (for example, 魔攻 -> 魔 + 攻). Such a
        // compound could previously be typed by hand, but it was absent from the
        // target-word list and therefore could not be selected in the dialog.
        // Offer short adjacent token sequences that actually occur contiguously
        // in the pre-conversion source text.
        QString compactRawText = currentEntry.rawOriginalText;
        compactRawText.remove(u' ');
        QSet<QString> targetChoices(currentTokens.cbegin(), currentTokens.cend());
        for (int first = 0; first < currentTokens.size(); ++first) {
            QString joined = currentTokens[first];
            for (int last = first + 1;
                 last < currentTokens.size() && last < first + 4;
                 ++last) {
                joined += currentTokens[last];
                if (joined.size() > 8) break;
                if (!compactRawText.contains(joined) || targetChoices.contains(joined))
                    continue;
                targetChoices.insert(joined);
                targetCombo->addItem(joined);
            }
        }
        const QString initialTarget = pendingReviewId > 0 ? pendingTargetSurface : misreadTargetSurface_;
        int clickedIndex = currentTokens.indexOf(initialTarget);
        if (clickedIndex >= 0) targetCombo->setCurrentIndex(clickedIndex);
        else if (!initialTarget.isEmpty()) targetCombo->setCurrentText(initialTarget);
        else targetCombo->setCurrentIndex(-1);
        settingsRow->addWidget(targetCombo, 1);
        settingsRow->addWidget(new QLabel(tr("前後 M 語:"), &dlg));
        QSpinBox* contextSpin = new QSpinBox(&dlg);
        contextSpin->setRange(1, 50);
        contextSpin->setValue(contextWordCount);
        settingsRow->addWidget(contextSpin);
        settingsRow->addWidget(new QLabel(tr("N-best数:"), &dlg));
        QSpinBox* nbestSpin = new QSpinBox(&dlg);
        nbestSpin->setRange(1, 100);
        nbestSpin->setValue(requestedNBest);
        settingsRow->addWidget(nbestSpin);
        QPushButton* refreshButton = new QPushButton(tr("候補を更新"), &dlg);
        settingsRow->addWidget(refreshButton);
        layout->addLayout(settingsRow);

        QLabel* contextLabel = new QLabel(&dlg);
        contextLabel->setWordWrap(true);
        contextLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(contextLabel);

        const auto& jumanSettings = ProfileManager::instance().settings().jyuman;
        const bool showJumanReference = jumanSettings.isJumanEnabled()
            && QFileInfo::exists(jumanSettings.jumanExePath);
        QLabel* jumanReferenceLabel = new QLabel(&dlg);
        jumanReferenceLabel->setWordWrap(true);
        jumanReferenceLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        jumanReferenceLabel->setStyleSheet(QStringLiteral(
            "padding:4px; background:#f3f7fb; color:#334; border:1px solid #ccd8e5;"));
        jumanReferenceLabel->setVisible(showJumanReference);
        layout->addWidget(jumanReferenceLabel);

        QLabel* candidateGuideLabel = new QLabel(
            tr("※ 正解欄は対象語彙の読みだけを判定します。対象語彙以外の誤読はこの登録では無視し、別の誤読として登録してください。"
               " 比較に不要な候補は行を右クリックして一時的に非表示にできます。"),
            &dlg);
        candidateGuideLabel->setWordWrap(true);
        candidateGuideLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        candidateGuideLabel->setStyleSheet(QStringLiteral("color:#555;"));
        layout->addWidget(candidateGuideLabel);

        QTableWidget* candidateTable = new QTableWidget(&dlg);
        candidateTable->setColumnCount(5);
        candidateTable->setHorizontalHeaderLabels({tr("正解"), tr("順位"), tr("コスト"), tr("表層"), tr("読み")});
        candidateTable->verticalHeader()->setVisible(false);
        candidateTable->verticalHeader()->setDefaultSectionSize(
            QFontMetrics(candidateTable->font()).height() + 10);
        candidateTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        candidateTable->setSelectionMode(QAbstractItemView::NoSelection);
        candidateTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        candidateTable->setWordWrap(false);
        candidateTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        candidateTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        candidateTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        candidateTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        candidateTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        // 長い文でも横スクロールで候補全体を確認できるよう、表層・読み列は
        // Stretchで画面幅へ押し込まず、ユーザーが境界をドラッグできる幅にする。
        candidateTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Interactive);
        candidateTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Interactive);
        // 読み列は固定幅で途中に区切らず、初期表示では表の右端まで使う。
        // 表層列との境界はInteractiveのままなので必要に応じて調整できる。
        candidateTable->horizontalHeader()->setStretchLastSection(true);
        candidateTable->setColumnWidth(3, 520);
        layout->addWidget(candidateTable, 1);
        connect(candidateTable, &QTableWidget::cellClicked, &dlg,
                [candidateTable](int row, int column) {
            // チェック欄自体はQtの標準動作に任せ、それ以外のセルを押した時だけ
            // 同じ行の正解チェックを切り替える。
            if (column == 0) return;
            QTableWidgetItem* checkItem = candidateTable->item(row, 0);
            if (!checkItem) return;
            checkItem->setCheckState(checkItem->checkState() == Qt::Checked
                                         ? Qt::Unchecked : Qt::Checked);
        });
        candidateTable->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(candidateTable, &QWidget::customContextMenuRequested, &dlg,
                [candidateTable](const QPoint& pos) {
            const QModelIndex index = candidateTable->indexAt(pos);
            QMenu menu(candidateTable);
            QAction* hideAction = menu.addAction(QObject::tr("この候補を非表示"));
            hideAction->setEnabled(index.isValid());
            QAction* restoreAction = menu.addAction(QObject::tr("非表示をすべて戻す"));
            bool hasHiddenRows = false;
            for (int row = 0; row < candidateTable->rowCount(); ++row) {
                if (candidateTable->isRowHidden(row)) {
                    hasHiddenRows = true;
                    break;
                }
            }
            restoreAction->setEnabled(hasHiddenRows);
            QAction* selected = menu.exec(candidateTable->viewport()->mapToGlobal(pos));
            if (selected == hideAction && index.isValid()) {
                candidateTable->setRowHidden(index.row(), true);
            } else if (selected == restoreAction) {
                for (int row = 0; row < candidateTable->rowCount(); ++row)
                    candidateTable->setRowHidden(row, false);
            }
        });

        QLineEdit* correctReadingEdit = new QLineEdit(&dlg);
        correctReadingEdit->setPlaceholderText(tr("正解候補が無い場合も入力できます（例: アケ）"));
        QLineEdit* commentEdit = new QLineEdit(&dlg);
        commentEdit->setPlaceholderText(tr("根拠、用法、保留理由など"));
        QHBoxLayout* readingRow = new QHBoxLayout();
        readingRow->addWidget(new QLabel(tr("正解読み:"), &dlg));
        readingRow->addWidget(correctReadingEdit, 1);
        layout->addLayout(readingRow);
        QHBoxLayout* commentRow = new QHBoxLayout();
        commentRow->addWidget(new QLabel(tr("コメント:"), &dlg));
        commentRow->addWidget(commentEdit, 1);
        layout->addLayout(commentRow);

        QCheckBox* confirmedCorrectCheck = new QCheckBox(
            tr("自動収集時の現在読みで正しい（正読例として学習）"), &dlg);
        confirmedCorrectCheck->setVisible(pendingReviewId > 0);
        layout->addWidget(confirmedCorrectCheck);
        QCheckBox* dbCorrectionWrongCheck = new QCheckBox(
            tr("DB補正が間違い"), &dlg);
        dbCorrectionWrongCheck->setToolTip(
            tr("ContextReadingDb / VocabularyDbの補正によって誤読になった場合にチェックします。"));
        layout->addWidget(dbCorrectionWrongCheck);
        auto candidateReading = [](const WakatiCorrectionWidget::NBestCandidate& c) {
            QString result;
            for (const QString& feature : c.features) {
                const QStringList fields = feature.split(u',');
                if (fields.size() > 7 && fields[7] != QStringLiteral("*")) result += fields[7];
            }
            return result;
        };
        auto targetReading = [](const WakatiCorrectionWidget::NBestCandidate& c, const QString& target) {
            if (target.isEmpty()) return QString();
            for (int first = 0; first < c.surfaces.size(); ++first) {
                QString joinedSurface;
                QString joinedReading;
                for (int i = first; i < c.surfaces.size(); ++i) {
                    joinedSurface += c.surfaces[i];
                    const QStringList fields = c.features.value(i).split(u',');
                    if (fields.size() > 7 && fields[7] != QStringLiteral("*")) joinedReading += fields[7];
                    if (joinedSurface == target) return joinedReading;
                    if (!target.startsWith(joinedSurface)) break;
                }
            }
            return QString();
        };
        // 1位候補との最長共通部分を残し、候補側で異なる単位だけを強調する。
        // 表層にはトークン列、読みには1文字ずつの列を渡す。
        auto targetReadingHtml = [](const WakatiCorrectionWidget::NBestCandidate& c,
                                    const QString& target) {
            int targetFirst = -1;
            int targetLast = -1;
            for (int first = 0; first < c.surfaces.size() && targetFirst < 0; ++first) {
                QString joined;
                for (int i = first; i < c.surfaces.size(); ++i) {
                    joined += c.surfaces[i];
                    if (joined == target) { targetFirst = first; targetLast = i; break; }
                    if (!target.startsWith(joined)) break;
                }
            }
            QString html;
            for (int i = 0; i < c.features.size(); ++i) {
                const QStringList fields = c.features[i].split(u',');
                QString escaped;
                if (c.unknownFlags.value(i, false)) {
                    escaped = QStringLiteral("［未知語:%1（読みなし）］")
                                  .arg(c.surfaces.value(i)).toHtmlEscaped();
                } else {
                    if (fields.size() <= 7 || fields[7] == QStringLiteral("*")) continue;
                    escaped = fields[7].toHtmlEscaped();
                }
                html += (i >= targetFirst && i <= targetLast)
                    ? QStringLiteral("<span style=\"color:#d32f2f;background-color:#fff2a8;\">%1</span>")
                          .arg(escaped)
                    : escaped;
            }
            return html;
        };
        bool candidatesDirty = false;
        int jumanRequestSerial = 0;
        auto rebuildCandidates = [&]() {
            targetSurface = targetCombo->currentText().trimmed();
            contextWordCount = contextSpin->value();
            requestedNBest = nbestSpin->value();

            QStringList allTokens;
            const PlaybackHistoryEntry previousEntry = reportPreviousEntry;
            const PlaybackHistoryEntry followingEntry = reportNextEntry;
            const QStringList previousTokens = previousEntry.originalText.split(u' ', Qt::SkipEmptyParts);
            const QStringList followingTokens = followingEntry.originalText.split(u' ', Qt::SkipEmptyParts);
            allTokens << previousTokens << currentTokens << followingTokens;
            int localTargetIndex = currentTokens.indexOf(targetSurface);
            int localTargetLength = localTargetIndex >= 0 ? 1 : 0;
            if (localTargetIndex < 0 && !targetSurface.isEmpty()) {
                for (int start = 0; start < currentTokens.size() && localTargetIndex < 0; ++start) {
                    QString joined;
                    for (int i = start; i < currentTokens.size(); ++i) {
                        joined += currentTokens[i];
                        if (joined == targetSurface) {
                            localTargetIndex = start;
                            localTargetLength = i - start + 1;
                            break;
                        }
                        if (!targetSurface.startsWith(joined)) break;
                    }
                }
            }
            if (localTargetIndex >= 0) {
                const int targetIndex = previousTokens.size() + localTargetIndex;
                const int first = qMax(0, targetIndex - contextWordCount);
                const int last = qMin(allTokens.size(),
                                      targetIndex + qMax(1, localTargetLength) + contextWordCount);
                learningContext = allTokens.mid(first, last - first).join(QString());
                contextLabel->setText(tr("解析文（対象の前後 %1 語）: %2")
                                          .arg(contextWordCount).arg(learningContext));
            } else {
                // 対象位置を特定できない時に先頭語を対象扱いすると、文の後半にある
                // 本当の対象（例: 猫猫）がN-best解析文から消える。現在文は必ず全て含め、
                // 前後文は指定語数だけ補助文脈として付ける。
                QStringList fallbackTokens;
                fallbackTokens << previousTokens.mid(qMax(0, previousTokens.size() - contextWordCount));
                fallbackTokens << currentTokens;
                fallbackTokens << followingTokens.mid(0, contextWordCount);
                learningContext = fallbackTokens.join(QString());
                contextLabel->setText(tr("解析文（対象位置を特定できないため現在文全体）: %1")
                                          .arg(learningContext));
            }

            if (showJumanReference) {
                const int requestSerial = ++jumanRequestSerial;
                const QString jumanInput = learningContext;
                jumanReferenceLabel->setProperty("requestSerial", requestSerial);
                jumanReferenceLabel->setText(tr("Juman++参考解析：解析中…"));
                auto* watcher = new QFutureWatcher<QString>(&dlg);
                connect(watcher, &QFutureWatcher<QString>::finished, &dlg,
                        [watcher, jumanReferenceLabel, requestSerial]() {
                    const QString result = watcher->result();
                    watcher->deleteLater();
                    if (jumanReferenceLabel->property("requestSerial").toInt() != requestSerial)
                        return;
                    jumanReferenceLabel->setText(result.isEmpty()
                        ? QObject::tr("Juman++参考解析：解析結果を取得できませんでした")
                        : QObject::tr("Juman++参考解析：%1").arg(result));
                });
                watcher->setFuture(QtConcurrent::run(jumanReferenceAnalysis, jumanInput));
            }

            const auto rawCandidates = runNBestAnalysis(learningContext, requestedNBest);
            // 分かち方だけが違い、最終的な読みが同じ候補は最上位の1件だけ表示する。
            nbestCandidates.clear();
            nbestOriginalRanks.clear();
            QStringList seenReadings;
            for (int i = 0; i < rawCandidates.size(); ++i) {
                const QString reading = candidateReading(rawCandidates[i]);
                // A standalone iteration mark may be returned as the literal reading "々"
                // (for example 蝶 / 々 -> チョウ々).  Keep valid compounds such as
                // 蝶々 -> チョウチョウ, but never offer a path whose reading still
                // contains an unexpanded iteration mark as a trainable N-best candidate.
                if (reading.contains(QChar(0x3005))) continue;
                if (seenReadings.contains(reading)) continue;
                seenReadings.append(reading);
                nbestCandidates.append(rawCandidates[i]);
                nbestOriginalRanks.append(i + 1);
            }
            candidateTable->setRowCount(nbestCandidates.size());
            for (int row = 0; row < nbestCandidates.size(); ++row) {
                const auto& c = nbestCandidates[row];
                QTableWidgetItem* check = new QTableWidgetItem();
                check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
                check->setCheckState(Qt::Unchecked);
                candidateTable->setItem(row, 0, check);
                candidateTable->setItem(row, 1, new QTableWidgetItem(QString::number(nbestOriginalRanks.value(row, row + 1))));
                candidateTable->setItem(row, 2, new QTableWidgetItem(QString::number(c.cost)));
                const QString surfaceText = c.surfaces.join(QStringLiteral(" "));
                const QString readingText = candidateReading(c);
                candidateTable->setItem(row, 3, new QTableWidgetItem(surfaceText));
                candidateTable->setItem(row, 4, new QTableWidgetItem(readingText));
                // 1位を含む全行を同じウィジェットで描画し、通常セルとHTMLラベルの
                // 余白・フォントメトリクス差による文字位置ずれを防ぐ。
                SelectableCandidateLabel* surfaceDiff = new SelectableCandidateLabel(
                    surfaceText.toHtmlEscaped(),
                    candidateTable);
                surfaceDiff->setTextFormat(Qt::RichText);
                surfaceDiff->setTextInteractionFlags(Qt::TextSelectableByMouse);
                surfaceDiff->clickAction = [candidateTable, row]() {
                    if (QTableWidgetItem* item = candidateTable->item(row, 0))
                        item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
                };
                surfaceDiff->setFont(candidateTable->font());
                surfaceDiff->setMargin(3);
                // 下敷きのQTableWidgetItemの文字が透けて重なって見えるのを防ぐため、
                // セルの背景色で不透明に塗り潰す。
                surfaceDiff->setAutoFillBackground(true);
                surfaceDiff->setBackgroundRole(QPalette::Base);
                candidateTable->setCellWidget(row, 3, surfaceDiff);

                SelectableCandidateLabel* readingDiff = new SelectableCandidateLabel(
                    targetReadingHtml(c, targetSurface),
                    candidateTable);
                readingDiff->setTextFormat(Qt::RichText);
                readingDiff->setTextInteractionFlags(Qt::TextSelectableByMouse);
                readingDiff->clickAction = [candidateTable, row]() {
                    if (QTableWidgetItem* item = candidateTable->item(row, 0))
                        item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
                };
                readingDiff->setFont(candidateTable->font());
                readingDiff->setMargin(3);
                readingDiff->setAutoFillBackground(true);
                readingDiff->setBackgroundRole(QPalette::Base);
                candidateTable->setCellWidget(row, 4, readingDiff);
            }
            candidatesDirty = false;
        };
        connect(refreshButton, &QPushButton::clicked, &dlg, rebuildCandidates);
        connect(targetCombo, &QComboBox::currentTextChanged, &dlg, [&candidatesDirty, refreshButton](const QString&) {
            candidatesDirty = true;
            refreshButton->setDefault(true); // 選択変更後はEnterで候補更新しやすくする
        });
        connect(contextSpin, &QSpinBox::valueChanged, &dlg, [&candidatesDirty](int) { candidatesDirty = true; });
        connect(nbestSpin, &QSpinBox::valueChanged, &dlg, [&candidatesDirty](int) { candidatesDirty = true; });
        rebuildCandidates();

        QCheckBox* bookmarkCheck = new QCheckBox(tr("この位置をブックマークに追加"), &dlg);
        bookmarkCheck->setChecked(ProfileManager::instance().settings().other.misreadReportBookmarkChecked);
        layout->addWidget(bookmarkCheck);
        QDialogButtonBox* buttons = new QDialogButtonBox(&dlg);
        QPushButton* registerContinueButton = nullptr;
        QPushButton* registerReturnButton = nullptr;
        QPushButton* registerAnotherTargetButton = nullptr;
        QPushButton* skipButton = nullptr;
        QPushButton* heldButton = nullptr;
        bool skipRequested = false;
        bool heldRequested = false;
        QEventLoop reportDialogLoop;
        if (pendingCountAtOpen > 0) {
            registerContinueButton = buttons->addButton(
                tr("登録して続ける"), QDialogButtonBox::AcceptRole);
            registerReturnButton = buttons->addButton(
                tr("登録して戻る"), QDialogButtonBox::AcceptRole);
            registerAnotherTargetButton = buttons->addButton(
                QString::fromUtf8(u8"登録してこの文内の別語彙"), QDialogButtonBox::AcceptRole);
            if (pendingReviewId > 0) {
                // 保存せず、ステータスも変えずに、他の溜まっている未確認例へ移動する。
                // この例はこのセッション中だけ再表示しないようにする。
                skipButton = buttons->addButton(tr("スキップして次へ"), QDialogButtonBox::RejectRole);
            }
            buttons->addButton(pendingReviewId > 0 ? tr("閉じる") : tr("キャンセル"),
                               QDialogButtonBox::RejectRole);
        } else {
            buttons->addButton(QDialogButtonBox::Ok);
            buttons->addButton(QDialogButtonBox::Cancel);
        }
        if (!reviewingHeld && heldCountAtOpen > 0)
            heldButton = buttons->addButton(tr("次の保留"), QDialogButtonBox::RejectRole);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::clicked, &dlg,
                [&](QAbstractButton* button) {
            if (button == registerContinueButton) continuePendingAfterCurrent = true;
            if (button == registerReturnButton) continuePendingAfterCurrent = false;
            if (button == registerAnotherTargetButton) {
                continuePendingAfterCurrent = false;
                registerAnotherTargetRequested = true;
            }
            if (button == skipButton) skipRequested = true;
            if (button == heldButton) heldRequested = true;
        });
        connect(buttons, &QDialogButtonBox::accepted, &dlg, [&]() {
            if (nbestCandidates.isEmpty()) {
                QMessageBox::information(&dlg, tr("N-best候補を生成できません"),
                    tr("MeCabのN-best候補が0件です。\n"
                       "辞書ビルド中は辞書の途中状態を参照しないようMeCab DLLを使用できません。\n"
                       "辞書ビルド完了後に「候補を更新」を押してから登録してください。"));
                return;
            }
            if (candidatesDirty) {
                QMessageBox::information(&dlg, tr("候補の更新"),
                    tr("対象語彙、前後語数、またはN-best数が変わっています。\n「候補を更新」を押してから登録してください。"));
                return;
            }
            // 連続確認ではaccept()でネイティブウィンドウを隠さず、内容を
            // 読み取るところまで現在のダイアログを表示したままにする。
            dlg.setResult(QDialog::Accepted);
            reportDialogLoop.quit();
        });
        connect(buttons, &QDialogButtonBox::rejected, &dlg, [&]() {
            if (skipRequested || heldRequested) {
                dlg.setResult(QDialog::Rejected);
                reportDialogLoop.quit();
            } else {
                dlg.reject();
            }
        });
        targetCombo->setFocus();
        // N-bestの長い表層・読みを毎回手で広げなくて済むよう、TextCanvasが表示されている
        // モニターの作業領域ほぼ全幅を使う。adjustSize()は指定幅を内容の最小幅へ戻して
        // しまうため、ここでは呼ばない。
        QScreen* targetScreen = screen();
        const QRect available = targetScreen
            ? targetScreen->availableGeometry()
            : QGuiApplication::primaryScreen()->availableGeometry();
        const int dialogMargin = 24;
        const int dialogWidth = qMax(980, available.width() - dialogMargin * 2);
        const int dialogHeight = qMin(qMax(680, available.height() * 4 / 5),
                                      available.height() - dialogMargin * 2);
        dlg.resize(dialogWidth, dialogHeight);
        dlg.move(available.left() + (available.width() - dialogWidth) / 2,
                 available.top() + dialogMargin);
        // exec()は親ウィンドウを操作不能にするため使用しない。ダイヤログ自体は
        // スタック上に保持したまま局所イベントループで終了を待ち、開いている間も
        // メイン画面のPlay/Pause操作を可能にする。確認対象は上でコピー済みなので、
        // 読み上げ位置が進んでもこのダイヤログの内容は変化しない。
        connect(&dlg, &QDialog::finished,
                &reportDialogLoop, &QEventLoop::quit);
        dlg.setWindowModality(Qt::NonModal);
        dlg.setModal(false);
        misreadReportDialogOpen_ = true;
        dlg.show();
        dlg.raise();
        dlg.activateWindow();
        reportDialogLoop.exec();
        misreadReportDialogOpen_ = false;
        if (dlg.result() != QDialog::Accepted) {
            if (heldRequested) {
                pendingReviewHeldMode_ = true;
                pendingReviewContinuous_ = true;
                QTimer::singleShot(0, this, &TextCanvas::exportMisreadReport);
                return;
            }
            if (skipRequested && pendingReviewId > 0) {
                // 再起動後にも同じ例を出さないよう、スキップをDBへ永続化する。
                const QString conn = QStringLiteral("pending_fifo_skip_%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                {
                    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                    db.setDatabaseName(QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite")));
                    if (db.open()) {
                        QSqlQuery q(db);
                        q.prepare(QStringLiteral(
                            "UPDATE pending_review SET status='skipped_manual',reviewed_at=? "
                            "WHERE id=? AND status IN ('pending','held_ai')"));
                        q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
                        q.addBindValue(pendingReviewId);
                        q.exec();
                        db.close();
                    }
                }
                QSqlDatabase::removeDatabase(conn);
                skippedPendingReviewIds_.insert(pendingReviewId);
                pendingReviewContinuous_ = true;
                QTimer::singleShot(0, this, &TextCanvas::exportMisreadReport);
                return;
            }
            pendingReviewContinuous_ = false;
            pendingReviewHeldMode_ = false;
            return;
        }
        targetSurface = targetCombo->currentText().trimmed();
        contextWordCount = contextSpin->value();
        requestedNBest = nbestSpin->value();
        correctReading = correctReadingEdit->text().trimmed();
        comment = commentEdit->text();
        confirmedCorrect = confirmedCorrectCheck->isChecked();
        dbCorrectionWrong = dbCorrectionWrongCheck->isChecked();
        if (confirmedCorrect) {
            correctReading = pendingObservedReading;
            labelSource = QStringLiteral("confirmed_correct");
            if (correctReading.isEmpty()) {
                QMessageBox::warning(this, tr("正読確認"),
                    tr("自動収集時の対象読みを取得できなかったため、正解読みを入力してください。"));
                return;
            }
        }
        correctCandidates.resize(nbestCandidates.size());
        for (int row = 0; row < nbestCandidates.size(); ++row) {
            correctCandidates[row] = candidateTable->item(row, 0)->checkState() == Qt::Checked;
            if (confirmedCorrect && targetReading(nbestCandidates[row], targetSurface) == correctReading)
                correctCandidates[row] = true;
            if (correctCandidates[row] && correctReading.isEmpty())
                correctReading = targetReading(nbestCandidates[row], targetSurface);
        }
        if (!correctReading.isEmpty() && !correctCandidates.contains(true)) {
            for (int row = 0; row < nbestCandidates.size(); ++row) {
                if (targetReading(nbestCandidates[row], targetSurface) == correctReading)
                    correctCandidates[row] = true;
            }
        }
        if (confirmedCorrect && !correctCandidates.contains(true)) {
            QMessageBox::warning(this, tr("正読確認"),
                tr("自動収集時の読みと一致する候補が、現在のN-best内にありません。\n"
                   "N-best数を増やして候補を更新するか、保留してください。"));
            return;
        }
        addBookmarkChecked = bookmarkCheck->isChecked();
        ProfileManager::instance().settings().other.misreadReportBookmarkChecked = addBookmarkChecked;
        ProfileManager::instance().save();
    }

    // 既存の misread_report_*.txt があれば（machineCode()が実行毎にブレても）
    // 一番新しく更新されたものに追記し続ける。無ければ新規作成（machineCodeで修飾）。
    if (pendingReviewId > 0 && continuePendingAfterCurrent) {
        const QString conn = QStringLiteral("pending_fifo_registering_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
            db.setDatabaseName(QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite")));
            if (db.open()) {
                QSqlQuery q(db);
                q.prepare(QStringLiteral("UPDATE pending_review SET status='registering' WHERE id=? AND status IN ('pending','held_ai')"));
                q.addBindValue(pendingReviewId);
                q.exec();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
    }

    const QString registrationFilePath = filePath;
    const auto registrationChunks = chunks;
    const int registrationCursorLine = cursorLine;
    const auto registrationTask = [=]() {
    static QMutex registrationMutex;
    QMutexLocker registrationLock(&registrationMutex);
    QString reportPath;
    {
        QDir dir(ProfileManager::misreadReportDir());
        QDir().mkpath(dir.absolutePath());
        QStringList existing = dir.entryList(QStringList() << "misread_report_*.txt",
                                              QDir::Files, QDir::Time);
        reportPath = !existing.isEmpty()
            ? dir.filePath(existing.first())
            : dir.filePath("misread_report_" + ProfileManager::machineCode() + ".txt");
    }
    QFile f(reportPath);
    if (!f.open(QIODevice::Append | QIODevice::Text)) {
        qWarning() << "[MisreadReport] レポートファイルを開けません:" << reportPath << f.errorString();
        if (pendingReviewId > 0) {
            const QString conn = QStringLiteral("pending_fifo_file_rollback_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
                db.setDatabaseName(QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite")));
                if (db.open()) {
                    QSqlQuery q(db);
                    q.prepare(QStringLiteral("UPDATE pending_review SET status='pending' WHERE id=? AND status='registering'"));
                    q.addBindValue(pendingReviewId);
                    q.exec();
                    db.close();
                }
            }
            QSqlDatabase::removeDatabase(conn);
        }
        return;
    }
    const qint64 reportOffset = f.size();
    const QString reportTimestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");
    QTextStream ts(&f);
    ts.setEncoding(QStringConverter::Utf8);
    ts << "==== " << reportTimestamp << " ====\n";
    if (!targetSurface.isEmpty())
        ts << "【対象語彙】" << targetSurface << "\n";
    if (!correctReading.isEmpty())
        ts << "【正解読み】" << correctReading << "\n";
    if (confirmedCorrect)
        ts << "【判定】自動収集時の読みで正しい\n";
    if (dbCorrectionWrong)
        ts << "【原因】DB補正が間違い\n";
    ts << "【N-best設定】前後 " << contextWordCount << " 語 / " << requestedNBest << " 候補\n";
    ts << "【N-best解析文】" << learningContext << "\n";
    for (int i = 0; i < nbestCandidates.size(); ++i) {
        const auto& c = nbestCandidates[i];
        QString reading;
        for (const QString& feature : c.features) {
            const QStringList fields = feature.split(u',');
            if (fields.size() > 7 && fields[7] != QStringLiteral("*")) reading += fields[7];
        }
        ts << (i < correctCandidates.size() && correctCandidates[i] ? "【正解候補】" : "【候補】")
           << nbestOriginalRanks.value(i, i + 1) << " cost=" << c.cost << " 表層=" << c.surfaces.join(' ')
           << " 読み=" << reading << "\n";
    }
    if (!comment.isEmpty())
        ts << "【コメント】" << comment << "\n";
    if (!prevBlock.isEmpty())
        ts << prevBlock.join('\n') << "\n";
    ts << currentBlock.join('\n') << "\n";
    if (!nextBlock.isEmpty())
        ts << nextBlock.join('\n') << "\n";
    ts << "\n";
    f.close();

    // 人が確認したN-best一式を、再学習・順位補正で直接利用できる構造で保存する。
    // 既存のtools/nbest_training/import_misread_nbest.pyが作るDBと同じ表を使う。
    QString trainingDbError;
    bool trainingSaved = false;
    {
        const QString connectionName = QStringLiteral("misread_nbest_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
            db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
            const QDir dbDir = QFileInfo(ProfileManager::contextReadingDbPath()).dir();
            const QString dbPath = dbDir.filePath(QStringLiteral("nbest_training.sqlite"));
            QDir().mkpath(dbDir.absolutePath());
            db.setDatabaseName(dbPath);
            if (!db.open()) {
                trainingDbError = db.lastError().text();
            } else {
                QSqlQuery q(db);
                const bool schemaOk =
                    q.exec(QStringLiteral(
                        "CREATE TABLE IF NOT EXISTS imports ("
                        "id INTEGER PRIMARY KEY AUTOINCREMENT, source_report TEXT NOT NULL, source_offset INTEGER NOT NULL, "
                        "report_timestamp TEXT, correct_reading TEXT, target_surface TEXT, previous_text TEXT, target_text TEXT, "
                        "following_text TEXT, context_text TEXT, dictionary_sha256 TEXT NOT NULL, nbest_count INTEGER NOT NULL, "
                        "provenance TEXT NOT NULL DEFAULT 'misread_report_manual', created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                        "db_correction_wrong INTEGER NOT NULL DEFAULT 0, "
                        "UNIQUE(source_report, source_offset, dictionary_sha256))")) &&
                    q.exec(QStringLiteral(
                        "CREATE TABLE IF NOT EXISTS candidates ("
                        "id INTEGER PRIMARY KEY AUTOINCREMENT, import_id INTEGER NOT NULL REFERENCES imports(id) ON DELETE CASCADE, "
                        "rank INTEGER NOT NULL, path_cost INTEGER NOT NULL, cost_delta INTEGER NOT NULL, surface_text TEXT NOT NULL, "
                        "reading_text TEXT NOT NULL, tokens_json TEXT NOT NULL, is_correct INTEGER NOT NULL DEFAULT 0, "
                        "UNIQUE(import_id, rank))"));
                if (!schemaOk) {
                    trainingDbError = q.lastError().text();
                } else {
                    bool hasCommentColumn = false;
                    bool hasDbCorrectionWrongColumn = false;
                    if (q.exec(QStringLiteral("PRAGMA table_info(imports)"))) {
                        while (q.next()) {
                            if (q.value(1).toString() == QStringLiteral("comment_text")) {
                                hasCommentColumn = true;
                            }
                            if (q.value(1).toString() == QStringLiteral("db_correction_wrong"))
                                hasDbCorrectionWrongColumn = true;
                        }
                    }
                    if (!hasCommentColumn && !q.exec(QStringLiteral("ALTER TABLE imports ADD COLUMN comment_text TEXT")))
                        trainingDbError = q.lastError().text();
                    if (!hasDbCorrectionWrongColumn &&
                        !q.exec(QStringLiteral("ALTER TABLE imports ADD COLUMN db_correction_wrong INTEGER NOT NULL DEFAULT 0")))
                        trainingDbError = q.lastError().text();

                    // sys.dicは約500MBあり、誤読登録のたびに全体SHA-256を計算すると
                    // OK押下後に長く待たされる。学習データの重複識別に必要なのは
                    // 「どの辞書版か」なので、絶対パス・サイズ・更新日時の組をハッシュする。
                    // 辞書ビルドで内容が変われば通常サイズまたは更新日時が変わるため十分識別できる。
                    QString dictionaryHash = QStringLiteral("unknown");
                    const QFileInfo dictionaryInfo(dbDir.filePath(QStringLiteral("../sys.dic")));
                    if (dictionaryInfo.exists()) {
                        const QByteArray fingerprint = QStringLiteral("%1|%2|%3")
                            .arg(dictionaryInfo.canonicalFilePath())
                            .arg(dictionaryInfo.size())
                            .arg(dictionaryInfo.lastModified().toMSecsSinceEpoch())
                            .toUtf8();
                        dictionaryHash = QString::fromLatin1(
                            QCryptographicHash::hash(fingerprint, QCryptographicHash::Sha256).toHex());
                    }

                    db.transaction();
                    q.prepare(QStringLiteral(
                        "INSERT INTO imports(source_report,source_offset,report_timestamp,correct_reading,target_surface,"
                        "previous_text,target_text,following_text,context_text,dictionary_sha256,nbest_count,provenance,comment_text,created_at,db_correction_wrong) "
                        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
                    q.addBindValue(reportPath);
                    q.addBindValue(reportOffset);
                    q.addBindValue(reportTimestamp);
                    // 対象語彙と正解候補の分割境界が異なる場合
                    // （例: 対象「人たち」、候補「料理人」+「たち」）、候補には
                    // 正解マークを付けられても targetReading() から対象部分だけの
                    // 読みを抽出できず、null QString のままになることがある。
                    // 既存DBの correct_reading は NOT NULL なので、候補の
                    // is_correct ラベルを保持したまま空文字列として保存する。
                    q.addBindValue(correctReading.isNull() ? QStringLiteral("") : correctReading);
                    q.addBindValue(targetSurface);
                    q.addBindValue(reportPreviousEntry.originalText);
                    q.addBindValue(reportCurrentEntry.originalText);
                    q.addBindValue(reportNextEntry.originalText);
                    q.addBindValue(learningContext);
                    q.addBindValue(dictionaryHash);
                    q.addBindValue(nbestCandidates.size());
                    q.addBindValue(labelSource);
                    q.addBindValue(comment);
                    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
                    q.addBindValue(dbCorrectionWrong ? 1 : 0);
                    if (!q.exec()) {
                        trainingDbError = q.lastError().text();
                        db.rollback();
                    } else {
                        const qlonglong importId = q.lastInsertId().toLongLong();
                        const long bestCost = nbestCandidates.isEmpty() ? 0 : nbestCandidates.first().cost;
                        bool candidatesOk = true;
                        for (int i = 0; i < nbestCandidates.size(); ++i) {
                            const auto& c = nbestCandidates[i];
                            QString reading;
                            QJsonArray tokenArray;
                            for (int j = 0; j < c.surfaces.size(); ++j) {
                                const QString feature = j < c.features.size() ? c.features[j] : QString();
                                const QStringList fields = feature.split(u',');
                                const QString tokenReading = fields.size() > 7 && fields[7] != QStringLiteral("*") ? fields[7] : QString();
                                reading += tokenReading;
                                QJsonObject token;
                                token.insert(QStringLiteral("surface"), c.surfaces[j]);
                                token.insert(QStringLiteral("feature"), feature);
                                token.insert(QStringLiteral("reading"), tokenReading);
                                tokenArray.append(token);
                            }
                            QSqlQuery cq(db);
                            cq.prepare(QStringLiteral(
                                "INSERT INTO candidates(import_id,rank,path_cost,cost_delta,surface_text,reading_text,tokens_json,is_correct) "
                                "VALUES(?,?,?,?,?,?,?,?)"));
                            cq.addBindValue(importId);
                            cq.addBindValue(nbestOriginalRanks.value(i, i + 1));
                            cq.addBindValue(static_cast<qlonglong>(c.cost));
                            cq.addBindValue(static_cast<qlonglong>(c.cost - bestCost));
                            cq.addBindValue(c.surfaces.join(QString()));
                            cq.addBindValue(reading);
                            cq.addBindValue(QString::fromUtf8(QJsonDocument(tokenArray).toJson(QJsonDocument::Compact)));
                            cq.addBindValue(i < correctCandidates.size() && correctCandidates[i] ? 1 : 0);
                            if (!cq.exec()) {
                                trainingDbError = cq.lastError().text();
                                candidatesOk = false;
                                break;
                            }
                        }
                        if (candidatesOk) {
                            trainingSaved = db.commit();
                            if (!trainingSaved) trainingDbError = db.lastError().text();
                        } else {
                            db.rollback();
                        }
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connectionName);
    }

    if (trainingSaved) {
        QVector<AutoCorpusEmission> confirmedBlocks;
        for (int i = 0; i < nbestCandidates.size(); ++i) {
            if (i >= correctCandidates.size() || !correctCandidates[i]) continue;
            const QString block = confirmedAutoCorpusBlock(
                nbestCandidates[i], targetSurface, correctReading);
            if (!block.isEmpty())
                confirmedBlocks.append({targetSurface, correctReading, block});
        }
        appendConfirmedAutoCorpus(confirmedBlocks);

        const QString conn = QStringLiteral("pending_fifo_done_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10000"));
            db.setDatabaseName(QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite")));
            if (db.open()) {
                QSqlQuery q(db);
                if (pendingReviewId > 0) {
                    q.prepare(QStringLiteral(
                        "UPDATE pending_review SET status=?,reviewed_at=? WHERE id=?"));
                    q.addBindValue(confirmedCorrect ? QStringLiteral("confirmed_correct")
                                                    : QStringLiteral("corrected"));
                    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
                    q.addBindValue(pendingReviewId);
                } else {
                    // 今回手動登録した文が自動FIFOにも既にあれば、直後に同じ文を
                    // 再表示しないよう確認済みにする。
                    QString compactCurrent = reportCurrentEntry.originalText;
                    compactCurrent.remove(u' ').remove(QChar(0x3000));
                    q.prepare(QStringLiteral(
                        "UPDATE pending_review SET status='covered_by_manual',reviewed_at=? "
                        "WHERE status='pending' AND target_surface=? AND "
                        "REPLACE(REPLACE(target_text,' ',''),'　','')=?"));
                    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
                    q.addBindValue(targetSurface);
                    q.addBindValue(compactCurrent);
                }
                q.exec();
                if (pendingReviewId > 0) {
                    QSqlQuery provisionalQuery(db);
                    provisionalQuery.prepare(QStringLiteral(
                        "SELECT current_reading FROM pending_review_context_decisions "
                        "WHERE pending_review_id=?"));
                    provisionalQuery.addBindValue(pendingReviewId);
                    QString provisionalReading;
                    if (provisionalQuery.exec() && provisionalQuery.next())
                        provisionalReading = provisionalQuery.value(0).toString();

                    auto normalizedForCompare = [](QString reading) {
                        reading.remove(u' ').remove(QChar(0x3000));
                        return KanaConverter::hiraganaToKatakana(reading);
                    };
                    if (!provisionalReading.isEmpty()
                            && normalizedForCompare(provisionalReading)
                                != normalizedForCompare(correctReading)) {
                        if (continuePendingAfterCurrent) {
                            // Keep this review session's baseline and priority snapshot.
                            // All changed baselines are applied together on the next normal open.
                            QSqlQuery deferQuery(db);
                            deferQuery.prepare(QStringLiteral(
                                "INSERT OR IGNORE INTO pending_review_deferred_recalc("
                                "reference_pending_id) VALUES(?)"));
                            deferQuery.addBindValue(pendingReviewId);
                            deferQuery.exec();
                        } else {
                            QSqlQuery restoreQuery(db);
                            restoreQuery.prepare(QStringLiteral(
                                "UPDATE pending_review SET status='pending',reviewed_at=NULL "
                                "WHERE status='context_redundant' AND id IN ("
                                "SELECT pending_review_id FROM pending_review_context_decisions "
                                "WHERE nearest_import_id=? AND auto_skipped=1)"));
                            restoreQuery.addBindValue(-pendingReviewId);
                            restoreQuery.exec();

                            QSqlQuery clearAuditQuery(db);
                            clearAuditQuery.prepare(QStringLiteral(
                                "DELETE FROM pending_review_context_decisions "
                                "WHERE nearest_import_id=?"));
                            clearAuditQuery.addBindValue(-pendingReviewId);
                            clearAuditQuery.exec();
                        }
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
    }

    QString bookmarkNote;
    if (addBookmarkChecked) {
        if (registrationFilePath.isEmpty()) {
            bookmarkNote = tr("\n（未保存のファイルのためブックマークは追加されませんでした）");
        } else {
            int bookmarkLine = -1;
            for (const auto& c : registrationChunks) {
                if (c.lineNumber >= 0) { bookmarkLine = c.lineNumber; break; }
            }
            if (bookmarkLine < 0) bookmarkLine = registrationCursorLine;
            // 一覧で同じ作品・同じ行付近の誤読を区別して選べるよう、
            // 自由コメントの有無にかかわらず対象語彙を必ずラベルへ含める。
            QString label = targetSurface.isEmpty()
                ? tr("誤読レポート")
                : tr("誤読: %1").arg(targetSurface);
            if (!comment.isEmpty())
                label += QStringLiteral(" / ") + comment;
            ProfileManager::instance().addBookmark(registrationFilePath, bookmarkLine, label);
        }
    }

    QString trainingNote;
    if (!trainingDbError.isEmpty())
        trainingNote = tr("\nN-best学習DBへの保存に失敗しました: %1").arg(trainingDbError);
    // 登録完了ダイアログは、保存処理中に遅れて表示されて再生再開操作を妨げるため無効化。
    // 必要になれば以下を戻せるよう削除せず残しておく。
    // QMessageBox::information(this, tr("誤読レポート"),
    //     tr("レポートとN-best学習データを追加しました:\n%1").arg(reportPath) + bookmarkNote + trainingNote);
    if (!trainingDbError.isEmpty())
        qWarning() << "[MisreadReport] N-best学習DBへの保存に失敗:" << trainingDbError;
    if (!trainingSaved && pendingReviewId > 0) {
        const QString rollbackConn = QStringLiteral("pending_fifo_rollback_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), rollbackConn);
            db.setDatabaseName(QDir(ProfileManager::misreadReportDir()).filePath(QStringLiteral("nbest_training.sqlite")));
            if (db.open()) {
                QSqlQuery q(db);
                q.prepare(QStringLiteral("UPDATE pending_review SET status='pending' WHERE id=? AND status='registering'"));
                q.addBindValue(pendingReviewId);
                q.exec();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(rollbackConn);
    }
    };

    QtConcurrent::run(registrationTask);
    if (registerAnotherTargetRequested) {
        reopenMisreadPreviousText_ = reportPreviousEntry.originalText;
        reopenMisreadCurrentText_ = reportCurrentEntry.originalText;
        reopenMisreadNextText_ = reportNextEntry.originalText;
        reopenMisreadLineNumber_ = reportCurrentEntry.lineNumber;
        reopenMisreadChunkId_ = reportCurrentEntry.chunkId;
        reopenMisreadSameContext_ = true;
        pendingReviewContinuous_ = true;
        pendingReviewHeldMode_ = false;
        QTimer::singleShot(0, this, &TextCanvas::exportMisreadReport);
        return;
    }
    if (pendingCountAtOpen > 0 && continuePendingAfterCurrent) {
        pendingReviewContinuous_ = true;
        QTimer::singleShot(0, this, &TextCanvas::exportMisreadReport);
        return;
    }
    pendingReviewContinuous_ = false;
    pendingReviewHeldMode_ = false;
}

// ブックマーク一覧ダイアログ。
// 従来はQMenuのサブメニュー（一覧＋削除用の別サブメニュー）で表示していたが、
// 件数が増えると画面を埋め尽くして2列表示になり、意図しない項目をクリックしやすい
// 問題があった。QTableWidgetは自然にスクロールする単一列リストになるため、
// この問題を避けられる。あわせてチェックボックスによる複数選択一括削除にも対応する。
void TextCanvas::showBookmarkListDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("ブックマーク一覧"));
    dlg.resize(420, 480);

    QVBoxLayout* layout = new QVBoxLayout(&dlg);

    QTableWidget* table = new QTableWidget(&dlg);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({ tr(""), tr("内容"), tr("登録日時") });
    // 内容列はファイル名（同一ファイルの登録が多いと横に長く並びがち）よりも
    // コメントを優先して見えるようにし、幅は自動で決めず手動リサイズ可能にする。
    // 登録日時は普段は狭く畳んでおき、必要なら横スクロールで見える程度でよい。
    table->horizontalHeader()->setStretchLastSection(false);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Interactive);
    table->setColumnWidth(1, 260);
    table->setColumnWidth(2, 90);
    table->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);

    auto reload = [this, table]() {
        table->setRowCount(0);
        const auto& bookmarks = ProfileManager::instance().settings().oper.bookmarks;
        table->setRowCount(bookmarks.size());
        for (int i = 0; i < bookmarks.size(); ++i) {
            const BookmarkEntry& bm = bookmarks[i];
            QTableWidgetItem* checkItem = new QTableWidgetItem();
            checkItem->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            checkItem->setCheckState(Qt::Unchecked);
            checkItem->setData(Qt::UserRole, i);  // ProfileManager側のインデックスを保持
            table->setItem(i, 0, checkItem);

            // 同一ファイルの登録が並ぶと毎回同じファイル名を読むことになり見分けづらいため、
            // コメントを先頭に出す（ファイル名 : 行目 は後ろに回す）。
            QString itemText;
            if (!bm.label.isEmpty()) itemText += QString("[%1]  ").arg(bm.label);
            itemText += tr("%1 : %2行目").arg(QFileInfo(bm.filePath).fileName()).arg(bm.line + 1);
            QTableWidgetItem* contentItem = new QTableWidgetItem(itemText);
            contentItem->setToolTip(bm.filePath);
            table->setItem(i, 1, contentItem);

            table->setItem(i, 2, new QTableWidgetItem(bm.dateTime));
        }
    };
    reload();

    auto jumpToBookmark = [this, &dlg](const BookmarkEntry& bm) {
        if (!QFile::exists(bm.filePath)) {
            QMessageBox::warning(this, tr("ファイルが見つかりません"),
                                 tr("次のファイルは存在しません:\n%1").arg(bm.filePath));
            return;
        }
        if (bm.filePath == filePath) {
            cursorLine = std::clamp(bm.line, 0, std::max(0, totalLines() - 1));
            cursorColumn = 0;
            ensureCursorVisible(true);
            update();
        } else {
            // 別ファイルへの切り替えは、再生中（Play/Pause）だとキャンバス内容と
            // 再生位置が食い違って事故になるため、Stop状態の時のみ許可する。
            if (PlayStateManager::instance().getPlayState() != PlayState::Stop) {
                QMessageBox::warning(this, tr("再生中は切り替えられません"),
                                     tr("再生中は他のファイルのブックマークへ移動できません。\n停止してから実行してください。"));
                return;
            }
            int codePage = detectFileCodePage(bm.filePath);
            if (codePage != -1) {
                pendingJumpLine = bm.line;
                pendingJumpCenter = true;
                setFile(bm.filePath, codePage);
            } else {
                QMessageBox::warning(this, tr("エラー"), tr("対応していない文字コードです:\n%1").arg(bm.filePath));
                return;
            }
        }
        dlg.accept();
    };

    connect(table, &QTableWidget::cellDoubleClicked, &dlg, [this, table, jumpToBookmark](int row, int) {
        const auto& bookmarks = ProfileManager::instance().settings().oper.bookmarks;
        int idx = table->item(row, 0)->data(Qt::UserRole).toInt();
        if (idx >= 0 && idx < bookmarks.size())
            jumpToBookmark(bookmarks[idx]);
    });

    QHBoxLayout* btnRow = new QHBoxLayout();
    QPushButton* jumpBtn = new QPushButton(tr("選択行にジャンプ"), &dlg);
    QPushButton* delBtn = new QPushButton(tr("チェック済みを削除"), &dlg);
    QPushButton* closeBtn = new QPushButton(tr("閉じる"), &dlg);
    btnRow->addWidget(jumpBtn);
    btnRow->addWidget(delBtn);
    btnRow->addStretch();
    btnRow->addWidget(closeBtn);
    layout->addLayout(btnRow);

    connect(jumpBtn, &QPushButton::clicked, &dlg, [this, table, jumpToBookmark]() {
        int row = table->currentRow();
        if (row < 0) return;
        const auto& bookmarks = ProfileManager::instance().settings().oper.bookmarks;
        int idx = table->item(row, 0)->data(Qt::UserRole).toInt();
        if (idx >= 0 && idx < bookmarks.size())
            jumpToBookmark(bookmarks[idx]);
    });

    connect(delBtn, &QPushButton::clicked, &dlg, [table, reload]() {
        QList<int> indices;
        for (int row = 0; row < table->rowCount(); ++row) {
            if (table->item(row, 0)->checkState() == Qt::Checked)
                indices << table->item(row, 0)->data(Qt::UserRole).toInt();
        }
        if (indices.isEmpty()) return;
        std::sort(indices.begin(), indices.end(), std::greater<int>());
        for (int idx : indices)
            ProfileManager::instance().removeBookmark(idx);
        reload();
    });

    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    dlg.exec();
}

void TextCanvas::startFeedToMecab(QObject* parent)
{
	feedLineIndex = cursorLine;
	mecabFeedNextText.clear();      // 前回セッションの残りをリセット
	mecabSentenceBuffer_.clear();
	mecabSentenceStartLine_ = cursorLine;
	g_feedExhausted.store(false);   // 新しい再生開始：終端フラグをリセット

	// 箇条書き判定用の代表的な最大行長。以前は再生開始・Pause再開のたびに
	// 文書全体をgetEffectiveLineText()で走査していたため、4万行級の小説では
	// キャッシュが冷えた後の初回発声まで十数秒かかっていた。
	// TextCanvasの生存中は値を再利用し、初回だけカーソル周辺を標本にする。
	if (maxLineLenSeen_ <= 0) {
		constexpr int kLineLengthSampleRadius = 512;
		const int begin = qMax(0, cursorLine - kLineLengthSampleRadius);
		const int end = qMin(static_cast<int>(lines.size()),
		                     cursorLine + kLineLengthSampleRadius + 1);
		for (int i = begin; i < end; ++i) {
			const int len = getEffectiveLineText(i).trimmed().length();
			if (len > maxLineLenSeen_) maxLineLenSeen_ = len;
		}
		if (maxLineLenSeen_ <= 0)
			maxLineLenSeen_ = 20;
	}

	qDebug() << "TextCanvas::startFeedToMecab():" << feedLineIndex << cursorLine << "maxLineLenSeen_=" << maxLineLenSeen_;
	// 初期データを mecabQueue に投入（DLL既ロード時の requestFeed 競合回避）
	onMecabFeedRequested();
#if 0
	connect(mecabThread, &MecabParserThread::requestFeed,
        this, &TextCanvas::onMecabFeedRequested,
        Qt::UniqueConnection);
    if (!mecabFeedTimer) {
        mecabFeedTimer = new QTimer(parent);
        connect(mecabFeedTimer, &QTimer::timeout, this, [=]() {
            int maxLines = static_cast<int>(lines.size());

            // Play または Pause のときだけ実行
			auto state = PlayStateManager::instance().getPlayState();
//            PlayState state = getPlayState();
            if (state != PlayState::Play && state != PlayState::Pause) {
                return;
            }

            while (!mecabQueue.full() && feedLineIndex < maxLines) {
                QString lineText = getEffectiveLineText(feedLineIndex);
                if (!lineText.trimmed().isEmpty()) {
                    MecabEntry entry;
                    entry.lineNumber = feedLineIndex;
                    entry.originalText = lineText;
                    mecabQueue.push(entry);
                }
                ++feedLineIndex;
            }

            if (feedLineIndex >= maxLines ) {
                mecabFeedTimer->stop();
            }
        });
    }
    mecabFeedTimer->start(100);
#endif
}

// 再生開始時に呼ばれる。このキャンバスに紐づくWebNovelFetchDialogが開いたまま
// （setFile()でのresume.json自動オープン、または右クリックメニューから開いた場合）
// まだ「取得開始」ボタンを押されていなければ、取得し忘れ防止のため自動的に押した
// ことにする。既に取得中・終了済みの場合は何もしない（onStartClicked相当の処理は
// WebNovelFetchDialog::autoStartIfIdle()内でstartButton_の有効/無効状態を見て判断）。
void TextCanvas::autoStartWebFetchIfDialogOpen()
{
    if (webFetchDialog_) {
        webFetchDialog_->autoStartIfIdle();
    }
}

#include <QString>
#include <QChar>
#include <QDebug>
#include <QRegularExpression>

bool containsStrictKanji(const QString& text) {
    static const QRegularExpression reKanji( QString("[一-龯]"));
    return reKanji.match(text).hasMatch();
}

bool containsHiragana(const QString& text) {
    static const QRegularExpression reHiragana( QString("[ぁ-ん]"));
    return reHiragana.match(text).hasMatch();
}

// 漢字で終わる場合、次行の先頭から漢字＋ひらがな列をアペンドする
QString appendIfKanjiEnds(const QString& line1, const QString& line2, int& appendCount) {
    appendCount = 0;
    if (line1.isEmpty() || line2.isEmpty())
        return line1;

    QChar lastChar = line1[line1.size() - 1];
    if (!containsStrictKanji(lastChar))
        return line1;  // 漢字で終わってなければそのまま

    QString result = line1;
    int i = 0;

    // 次行の先頭から漢字を連結
    while (i < line2.size() && containsStrictKanji(line2[i])) {
        result += line2[i];
        ++i;
    }

    // さらにその後のひらがなを連結
    while (i < line2.size() && containsHiragana(line2[i])) {
        result += line2[i];
        ++i;
    }

    appendCount = i;
    return result;
}


void TextCanvas::onMecabFeedRequested() {
	// 文末とみなす文字
	auto endsWithSentencePunct = [](const QString& s) -> bool {
		if (s.isEmpty()) return false;
		QChar c = s[s.size() - 1];
		return c == u'。' || c == u'！' || c == u'？' || c == u'…'
			|| c == u'!'  || c == u'?' || c == u'」' || c == u'』'
			|| c == u'>'  || c == u'）' || c == u')';
	};

	// 行末が英数字（半角/全角）かどうか。英数字トークンの直後で改行された行は、
	// 段落区切りか単なる折り返しかの判別が入力ソース（PDF/Web取得は30字前後で
	// 機械的に折り返し、通常のテキストファイルは元の改行のまま）によって不安定なため、
	// 改行の種類を問わず一律で読点相当の無音を挟む（例:「MP 999」改行「が減った」で
	// 999と次行の文字が無音なしで連結される誤読を防ぐ）。
	auto endsWithAlnum = [](const QString& s) -> bool {
		if (s.isEmpty()) return false;
		static const QRegularExpression reAlnum(QStringLiteral("[0-9A-Za-z０-９Ａ-Ｚａ-ｚ]$"));
		return reAlnum.match(s).hasMatch();
	};

	// 行が埋まっていない（折り返しでない）と判断する閾値
	// 原稿用紙のマス数は文書によって異なる（20文字とは限らない）ため、
	// 文書中で実際に観測された最大行長 - 1 を「フル幅未満」の基準とする。
	// 最大行長が取得できない場合のフォールバック値。
	constexpr int kShortLineThreshold = 19;

	auto flushBuffer = [&]() {
		if (mecabSentenceBuffer_.isEmpty()) return;
		MecabEntry entry;
		entry.lineNumber   = mecabSentenceStartLine_;
		entry.originalText = mecabSentenceBuffer_;
		mecabQueue.push(entry);
		qDebug() << "TextCanvas::onMecabFeedRequested() push:" << mecabSentenceStartLine_ << mecabSentenceBuffer_;
		// 診断用: 短い見出し行等が読み上げから消える不具合の原因調査のため一時的に追加
#if 0
		if (ProfileManager::instance().settings().other.showReadingLog)
			logQueue.push(QString("[TextFeed] L:%1 push:'%2'").arg(mecabSentenceStartLine_).arg(mecabSentenceBuffer_));
#endif
		mecabSentenceBuffer_.clear();
	};

	qDebug() << "onMecabFeedRequested: feedLineIndex=" << feedLineIndex << "lines.size()=" << lines.size();

	while (!mecabQueue.full() && feedLineIndex < (int)lines.size()) {
		QString line = getEffectiveLineText(feedLineIndex).trimmed();
		int lineNo = feedLineIndex;
		++feedLineIndex;

		if (line.isEmpty()) {
			// 空行 = 段落区切り。ここでflushすると直前の文脈（品詞連接）が切れて
			// 誤読の原因になる（例: 「育てる」→空行→「方が」でホウ→カタに誤判定）ため、
			// flushせずスキップし、バッファに次行をそのまま連結させる。
			qDebug() << "[emptyLine] lineNo=" << lineNo
			         << "rawUntrimmed=" << getEffectiveLineText(lineNo)
			         << "buffer=" << mecabSentenceBuffer_;
			continue;
		}

		// バッファが空なら開始行を記録
		if (mecabSentenceBuffer_.isEmpty()) {
			mecabSentenceStartLine_ = lineNo;
			// 行頭の読点は、テキストキャンバスの折り返しで前行末の読点が
			// 本行頭に取り残された誤配置である可能性が高い（前の文脈は既にflush済みで失われている）。
			// そのまま渡すと文頭に無意味な「、」だけが浮いて読まれてしまうため除去する。
			while (!line.isEmpty() && (line[0] == u'、' || line[0] == u'，')) {
				line.remove(0, 1);
			}
			if (line.isEmpty())
				continue;
		}

		mecabSentenceBuffer_ += line;

		// フル幅未満の行 → 段落が自然に終わった行とみなす（文書の実際の最大行長から動的に算出）。
		int shortLineThreshold = maxLineLenSeen_ > 1 ? maxLineLenSeen_ - 1 : kShortLineThreshold;
		// 箇条書き・見出し等と断定してよいのは、最大行長に対して極端に短い行のみ。
		// （「フル幅未満」全体を箇条書き扱いにすると、PDF抽出テキスト等の行長が
		// 揃わない文書で通常の地の文まで誤って箇条書き扱いされてしまう。）
		int bulletThreshold = maxLineLenSeen_ > 1 ? qMax(1, maxLineLenSeen_ / 5) : kShortLineThreshold;

		if (endsWithSentencePunct(line)) {
			// 文末句読点で確定
			flushBuffer();
		} else if (line.length() <= shortLineThreshold) {
			// 短い行 → 内部に区切り文字があるか確認（行末が語の断片の可能性）
			// 例: 「小さくまとまっている。間」→ 「間」は「間違いなく」の断片
			// 例: 「弾き飛ばされ、二、三」→ 「三」は「三人」の断片
			auto isSplitPoint = [&](int pos) -> bool {
				const QChar c = line[pos];
				if (c == u',' || c == u'，') {
					// 3桁区切りのカンマは文の区切りではない。
					// 例: 24,000 / 1,234,567。空白入りや12,34は従来どおり区切る。
					int digitsBefore = 0;
					for (int i = pos - 1; i >= 0 && line[i].isDigit() && digitsBefore < 4; --i)
						++digitsBefore;
					int digitsAfter = 0;
					for (int i = pos + 1; i < line.size() && line[i].isDigit() && digitsAfter < 4; ++i)
						++digitsAfter;
					const int afterGroup = pos + 1 + digitsAfter;
					const bool validFollowingBoundary =
						afterGroup >= line.size() || !line[afterGroup].isDigit();
					if (digitsBefore >= 1 && digitsBefore <= 3 && digitsAfter == 3 && validFollowingBoundary)
						return false;
				}
				return endsWithSentencePunct(QString(c)) || c == u'、' || c == u'，';
			};
			int lastPunctPos = -1;
			for (int i = line.length() - 2; i >= 0; --i) {
				if (isSplitPoint(i)) {
					lastPunctPos = i;
					break;
				}
			}
			qDebug() << "[shortLine] line=" << line << "len=" << line.length()
			         << "threshold=" << shortLineThreshold << "lastPunctPos=" << lastPunctPos;
			if (lastPunctPos >= 0) {
				// 内部区切りあり → そこまでflushし、残りは次行と連結
				QString fragment = line.mid(lastPunctPos + 1);
				mecabSentenceBuffer_.chop(fragment.length());
				qDebug() << "[shortLine] fragment=" << fragment << "flushing=" << mecabSentenceBuffer_;
				flushBuffer();
				mecabSentenceBuffer_ = fragment;
				mecabSentenceStartLine_ = lineNo;
				if (endsWithAlnum(fragment) && !fragment.endsWith(u'、') && !fragment.endsWith(u'，')) {
					mecabSentenceBuffer_ += QStringLiteral("、");
					qDebug() << "[alnumEnd] lineNo=" << lineNo << "fragment=" << fragment << "→ 読点付加";
				}
			} else if (line.length() <= bulletThreshold &&
			           !containsHiragana(QString(line[line.length() - 1]))) {
				// 内部区切りなし＋最大行長に対して極端に短い＋行末がひらがなでない
				// （タイトル行・箇条書き等の可能性が高い）→ 。、付加してflush
				mecabSentenceBuffer_ += QStringLiteral("。、");
				qDebug() << "[shortLine] no split, flushing=" << mecabSentenceBuffer_;
				flushBuffer();
			} else {
				// 内部区切りなしだが箇条書きと断定できない行
				// （行末がひらがな＝単語途中の改行の可能性、または長さが箇条書き閾値超）
				// → 区切りを付加せず、バッファに保持したまま次行と連結する。
				qDebug() << "[shortLine] no split but not a bullet, treat as continuation:" << line
				         << "bulletThreshold=" << bulletThreshold;
				if (ProfileManager::instance().settings().other.showReadingLog)
					logQueue.push(QString("[TextFeed] L:%1 継続扱い(未flush):'%2' bulletThreshold=%3")
						.arg(lineNo).arg(line).arg(bulletThreshold));
				if (endsWithAlnum(line) && !line.endsWith(u'、') && !line.endsWith(u'，')) {
					mecabSentenceBuffer_ += QStringLiteral("、");
					qDebug() << "[alnumEnd] lineNo=" << lineNo << "line=" << line << "→ 読点付加";
				}
			}
		} else {
			qDebug() << "[longLine] no punct, accumulate. lineNo=" << lineNo << "line=" << line
			         << "len=" << line.length() << "shortLineThreshold=" << shortLineThreshold
			         << "buffer=" << mecabSentenceBuffer_;
			if (endsWithAlnum(line) && !line.endsWith(u'、') && !line.endsWith(u'，')) {
				mecabSentenceBuffer_ += QStringLiteral("、");
				qDebug() << "[alnumEnd] lineNo=" << lineNo << "line=" << line << "→ 読点付加";
			}
		}
		// それ以外（長い行で句読点なし）→ バッファに溜めて次行を待つ
	}

	// 末尾に達したらバッファを flush（最終チャンク）
	if (feedLineIndex >= (int)lines.size() && !mecabSentenceBuffer_.isEmpty()) {
		if (!endsWithSentencePunct(mecabSentenceBuffer_))
			mecabSentenceBuffer_ += QStringLiteral("。、");
		flushBuffer();
	}

	// 末尾まで送り終え、バッファも空 → もう新規行は来ない（全文終端検知用）
	if (feedLineIndex >= (int)lines.size() && mecabSentenceBuffer_.isEmpty()) {
		g_feedExhausted.store(true);
	}
}

// TextCanvas.cpp
void TextCanvas::setMecabThread(MecabParserThread* thread) {
	if (mecabThread) {
		disconnect(mecabThread, nullptr, this, nullptr); // 旧接続を解除
	}
	mecabThread = thread;
	connect(mecabThread, &MecabParserThread::requestFeed,
	        this, &TextCanvas::onMecabFeedRequested);
}


#if 0 // WakatiCorrectionWidget/確認キュー機能: 2026-07-30時点で不要のため無効化（復活の可能性あり、削除しない）
void TextCanvas::showWakatiCorrection()
{
    if (!wakatiWidget_) {
        // 初回生成
//        wakatiWidget_ = new WakatiCorrectionWidget(&VocabDb_, nullptr);
        wakatiWidget_ = new WakatiCorrectionWidget(nullptr);
        wakatiWidget_->setAttribute(Qt::WA_DeleteOnClose, false);
        connect(wakatiWidget_, &WakatiCorrectionWidget::requestScrollToLine,
                this, &TextCanvas::setPlaybackLine);
        if (MainWindow* mw = qobject_cast<MainWindow*>(window()))
            wakatiWidget_->setInfoWindow(mw->getInfoWindow());
        if (!filePath.isEmpty())
            wakatiWidget_->setCurrentFilePath(filePath);

        // サイズ・位置の復元
        const auto &settings = ProfileManager::instance().settings();
        if (!settings.oper.WakatiCorrctGeo.isEmpty()) {
            // 保存済みジオメトリを復元（画面外チェックのみ）
            wakatiWidget_->restoreGeometry(settings.oper.WakatiCorrctGeo);
            ensureOnScreen(wakatiWidget_);
        } else {
            // 初回: MainWindow の左横に配置（MainWindow は動かさない）
            QWidget* mw = window();
            QScreen* screen = mw ? mw->screen() : QGuiApplication::primaryScreen();
            QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
            int maxH = avail.height() * 80 / 100;
            constexpr int wakatiWidth = 350;
            if (mw) {
                QRect mwFrame = mw->frameGeometry();
                int h = std::min(mwFrame.height(), maxH);
                int x = std::max(avail.left(), mwFrame.left() - wakatiWidth - 30);  // 枠+隙間分を余分に引く
                wakatiWidget_->resize(wakatiWidth, h);
                wakatiWidget_->move(x, mwFrame.top());
            } else {
                wakatiWidget_->resize(wakatiWidth, std::min(700, maxH));
            }
        }
    }

    // 既に表示中（最小化でもない）→ Z順だけ上に持ってくる（フォーカスは奪わない）
    if (wakatiWidget_->isVisible() && !wakatiWidget_->isMinimized()) {
        wakatiWidget_->raise();
        return;
    }

    // 最小化解除 → 表示 → 最前面化
    if (wakatiWidget_->isMinimized())
        wakatiWidget_->setWindowState(wakatiWidget_->windowState() & ~Qt::WindowMinimized);
    wakatiWidget_->show();
    wakatiWidget_->raise();
    wakatiWidget_->activateWindow();
}
#endif // WakatiCorrectionWidget/確認キュー機能 無効化ここまで


void TextCanvas::closeEvent(QCloseEvent* e) {
//    if (wakatiWidget_) {
//        // 終了時は「本当に閉じる」
//        wakatiWidget_->closeForAppShutdown();
//        // 念のため可視中なら一旦隠す（見た目のケア）
//        wakatiWidget_->hide();
//        // 破棄を任意で保証したいなら：
//        wakatiWidget_->deleteLater();
//    }
//    QWidget::closeEvent(e);
}
