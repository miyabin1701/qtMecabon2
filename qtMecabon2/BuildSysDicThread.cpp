// buildsysdicthread.cpp

#include "BuildSysDicThread.h"
#include "profilemanager.h"
#include "Globals.h"
#include <QProcess>
#include <QFileInfo>
#include <QProcess>
//#include <QTextCodec>
#include <QDebug>
#include <QStringList>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QStringConverter>
#include <functional>
#include <QScopeGuard>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QSet>
#include <QSaveFile>
#include <QLockFile>
#include <QHash>
#include <algorithm>

#ifdef Q_OS_WIN
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

// 前方宣言（定義は下方にある）
bool isRebuildRequired(const QStringList& inputPaths, const QStringList& outputPaths, SharedQueue<QString>* logQueue);

// Windowsでは、既存のMeCab/VOICEVOXインスタンスがsys.dicを開いている間に
// 最終インデックスを置換できない。ビルドでseedやmodelを変更する前に、共有なしで
// 開けることを確認して、最終段階で初めて失敗する状況を防ぐ。
static bool canOpenDictionaryExclusively(const QString& path, QString* errorDetail)
{
    if (!QFileInfo::exists(path))
        return true; // 初回ビルド

#ifdef Q_OS_WIN
    const QString nativePath = QDir::toNativeSeparators(path);
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(nativePath.utf16()),
                                GENERIC_READ,
                                0, // FILE_SHARE_*なし: 他プロセスのハンドルも検出
                                nullptr,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (errorDetail)
            *errorDetail = QStringLiteral("Win32 error %1").arg(GetLastError());
        return false;
    }
    CloseHandle(handle);
    return true;
#else
    Q_UNUSED(errorDetail);
    QFile file(path);
    return file.open(QIODevice::ReadOnly);
#endif
}

// mycorpus/autocorpusが大きくなったら、古い確定文をcorpus_largeへ昇格する。
// EOSまでを1ブロックとして扱い、各ファイルの最新分は個別補正用に残す。
static bool stripUtf8BomFromCorpusInputs(const QString& seedDir, SharedQueue<QString>* logQueue)
{
    QDir dir(seedDir);
    QStringList names = { QStringLiteral("corpus"), QStringLiteral("corpus_large") };
    names.append(dir.entryList(
        { QStringLiteral("mycorpus*.txt"), QStringLiteral("autocorpus*.txt") },
        QDir::Files, QDir::Name));
    names.removeDuplicates();

    for (const QString& name : names) {
        const QString path = dir.filePath(name);
        QFile input(path);
        if (!input.exists()) continue;
        if (!input.open(QIODevice::ReadOnly)) return false;
        QByteArray bytes = input.readAll();
        input.close();
        if (!bytes.startsWith("\xEF\xBB\xBF")) continue;

        bytes.remove(0, 3);
        QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly)
            || output.write(bytes) != bytes.size()
            || !output.commit()) {
            return false;
        }
        if (logQueue)
            logQueue->push(QString("⚠ UTF-8 BOM除去（cost-train先頭表層の誤認防止）: %1").arg(name));
    }
    return true;
}

static bool compactUserCorpora(const QString& seedDir, SharedQueue<QString>* logQueue)
{
    constexpr int kDefaultCompactThreshold = 10000;
    constexpr int kDefaultRecentBlocksToKeep = 2000;
    int compactThreshold = kDefaultCompactThreshold;
    int recentBlocksToKeep = kDefaultRecentBlocksToKeep;

    // 自動テスト用の一時指定。通常起動では未設定なので本番値のままになる。
    // 永続設定へ入れないことで、低い閾値の戻し忘れによる実データ整理を防ぐ。
    bool thresholdOk = false;
    const int testThreshold = qEnvironmentVariableIntValue(
        "QTMECABON_TEST_CORPUS_COMPACT_THRESHOLD", &thresholdOk);
    if (thresholdOk && testThreshold >= 2) {
        compactThreshold = testThreshold;
        recentBlocksToKeep = qMax(1, compactThreshold / 5);
    }
    bool keepOk = false;
    const int testKeep = qEnvironmentVariableIntValue(
        "QTMECABON_TEST_CORPUS_COMPACT_KEEP", &keepOk);
    if (keepOk && testKeep >= 0 && testKeep < compactThreshold)
        recentBlocksToKeep = testKeep;
    if ((thresholdOk || keepOk) && logQueue) {
        logQueue->push(QString("🧪 コーパス整理テスト閾値: %1文、保持: %2文")
            .arg(compactThreshold).arg(recentBlocksToKeep));
    }

    QDir dir(seedDir);
    const QFileInfoList sources = dir.entryInfoList(
        { QStringLiteral("mycorpus*.txt"), QStringLiteral("autocorpus*.txt") },
        QDir::Files, QDir::Name);
    if (sources.isEmpty()) return true;

    const QString largePath = dir.filePath(QStringLiteral("corpus_large"));
    QLockFile largeLock(largePath + QStringLiteral(".lock"));
    largeLock.setStaleLockTime(30000);
    if (!largeLock.tryLock(5000)) {
        if (logQueue) logQueue->push(QStringLiteral("⚠ corpus_large整理ロックを取得できないため、今回の統合をスキップします。"));
        return true;
    }

    auto blockHash = [](const QString& block) {
        return QCryptographicHash::hash(block.toUtf8(), QCryptographicHash::Sha256);
    };

    // 既存corpus_largeの完全なEOSブロックをハッシュ化する。
    QSet<QByteArray> existingHashes;
    QFile largeRead(largePath);
    if (largeRead.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&largeRead);
        in.setEncoding(QStringConverter::Utf8);
        QString block;
        while (!in.atEnd()) {
            const QString line = in.readLine();
            block += line + QChar(u'\n');
            if (line == QStringLiteral("EOS")) {
                existingHashes.insert(blockHash(block));
                block.clear();
            }
        }
    }

    for (const QFileInfo& sourceInfo : sources) {
        const QString sourcePath = sourceInfo.absoluteFilePath();
        QLockFile sourceLock(sourcePath + QStringLiteral(".lock"));
        sourceLock.setStaleLockTime(30000);
        if (!sourceLock.tryLock(5000)) {
            if (logQueue) logQueue->push(QString("⚠ %1 は追記中のため、今回の整理をスキップします。").arg(sourceInfo.fileName()));
            continue;
        }

        QFile source(sourcePath);
        if (!source.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (logQueue) logQueue->push(QString("⚠ コーパスを開けません: %1").arg(sourceInfo.fileName()));
            continue;
        }
        QTextStream sourceIn(&source);
        sourceIn.setEncoding(QStringConverter::Utf8);
        QStringList blocks;
        QString currentBlock;
        while (!sourceIn.atEnd()) {
            const QString line = sourceIn.readLine();
            currentBlock += line + QChar(u'\n');
            if (line == QStringLiteral("EOS")) {
                blocks.append(currentBlock);
                currentBlock.clear();
            }
        }
        source.close();

        if (blocks.size() <= compactThreshold) continue;
        const int promoteCount = blocks.size() - recentBlocksToKeep;
        QFile largeAppend(largePath);
        if (!largeAppend.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            if (logQueue) logQueue->push(QStringLiteral("❌ corpus_largeへ追記できません。"));
            return false;
        }
        QTextStream largeOut(&largeAppend);
        largeOut.setEncoding(QStringConverter::Utf8);
        int appended = 0;
        int duplicates = 0;
        for (int i = 0; i < promoteCount; ++i) {
            const QByteArray hash = blockHash(blocks.at(i));
            if (existingHashes.contains(hash)) {
                ++duplicates;
                continue;
            }
            largeOut << blocks.at(i);
            existingHashes.insert(hash);
            ++appended;
        }
        largeOut.flush();
        if (largeAppend.error() != QFileDevice::NoError) {
            if (logQueue) logQueue->push(QStringLiteral("❌ corpus_largeへの追記中にエラーが発生しました。"));
            return false;
        }
        largeAppend.close();

        // corpus_largeへの追記成功後にだけ、元ファイルを最新分へ縮小する。
        // 途中終了で両方に残っても次回のハッシュ照合で重複追加されない。
        QSaveFile compacted(sourcePath);
        if (!compacted.open(QIODevice::WriteOnly | QIODevice::Text)) {
            if (logQueue) logQueue->push(QString("❌ 整理後コーパスを保存できません: %1").arg(sourceInfo.fileName()));
            return false;
        }
        QTextStream compactedOut(&compacted);
        compactedOut.setEncoding(QStringConverter::Utf8);
        for (int i = promoteCount; i < blocks.size(); ++i)
            compactedOut << blocks.at(i);
        // EOSで閉じていない編集中の末尾は移動せず、そのまま保持する。
        compactedOut << currentBlock;
        compactedOut.flush();
        if (!compacted.commit()) {
            if (logQueue) logQueue->push(QString("❌ 整理後コーパスの確定に失敗しました: %1").arg(sourceInfo.fileName()));
            return false;
        }
        if (logQueue) {
            logQueue->push(QString("📚 %1: %2文をcorpus_largeへ整理（新規%3、重複%4、最新%5文を保持）")
                .arg(sourceInfo.fileName()).arg(promoteCount).arg(appended)
                .arg(duplicates).arg(recentBlocksToKeep));
        }
    }
    return true;
}

// -----------------------------------------------------------------------
// NEologd CSV 変換ユーティリティ
// -----------------------------------------------------------------------

// カタカナ文字列のモーラ数を返す（結合小書きカナ ァィゥェォャュョ は前音節に属し0モーラ）
static int countMorae(const QString& kana) {
    static const QString combining = QStringLiteral("ァィゥェォャュョ");
    int count = 0;
    for (QChar c : kana) {
        if (!combining.contains(c))
            ++count;
    }
    return count;
}

// 読みフィールドに長音変換を適用して発音フィールドを生成する
// ルール: オ行カナ + ウ → オ行カナ + ー、ウ行カナ + ウ → ウ行カナ + ー
static QString toHatsuon(const QString& kana) {
    static const QString oRow  = QStringLiteral("オコソトノホモヨロゴゾドボポヲ");
    static const QString uRow  = QStringLiteral("ウクスツヌフムユルグズヅブプ");
    QString r;
    r.reserve(kana.size());
    for (int i = 0; i < kana.size(); ++i) {
        QChar c = kana[i];
        if (i + 1 < kana.size() && kana[i + 1] == u'\u30A6') { // ウ
            if (oRow.contains(c) || uRow.contains(c)) {
                r += c;
                r += QChar(u'\u30FC'); // ー
                ++i;
                continue;
            }
        }
        r += c;
    }
    return r;
}

// 13フィールドの NEologd CSV 行を 15フィールドの OpenJTalk/UniDic 形式に変換する
// 返り値が空文字列の場合は行をスキップ
static QString convertNeologdLine(const QString& line) {
    const QStringList f = line.split(u',');
    if (f.size() < 13) return QString(); // フィールド不足 → スキップ
    if (f.size() >= 15) return line;     // 既に変換済み → そのまま返す

    // field[11] = 読み (yomi)、field[12] = 発音 (hatsuon)
    QString hatsuon = f[12];
    // 発音が読みと同じなら長音変換を試みる
    if (hatsuon == f[11])
        hatsuon = toHatsuon(hatsuon);

    const int n = countMorae(hatsuon);

    QStringList result = f;
    result[12] = hatsuon;
    result.append(QString("0/%1").arg(n)); // field 14: アクセント型（平板・フォールバック）
    result.append(QStringLiteral("C2"));   // field 15: 語種/結合型（デフォルト C2）
    return result.join(u',');
}

// 15フィールドCSV行から、lid/rid/cost（fields[1..3]、NEologdのバージョン更新で変動する）と
// accent/class（fields[13,14]、変換時に機械的に再計算されるため常に一致する）を除いた
// 安定キーを生成する。除外対象リスト（.removed）の照合はこのキーで行うことで、
// 元データのバージョンが変わってcost等が変化しても正しく除去できるようにする。
static QString stableEntryKey(const QStringList& f)
{
    if (f.size() < 13) return QString();
    // surface + pos1..pos6 + base_form + reading + pronunciation
    return f[0] + QChar(u'\u001F') + f.mid(4, 9).join(QChar(u'\u001F'));
}

// .removed ファイル（確定済み除外対象エントリの完全行ログ、15フィールド形式）を読み込み、
// 安定キーの集合を返す。ファイルが存在しない場合は空集合（フィルタなし）。
static QSet<QString> loadRemovedKeys(const QString& removedPath)
{
    QSet<QString> keys;
    QFile f(removedPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return keys;
    QTextStream ts(&f);
    ts.setEncoding(QStringConverter::Utf8);
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.isEmpty()) continue;
        const QString key = stableEntryKey(line.split(u','));
        if (!key.isEmpty())
            keys.insert(key);
    }
    return keys;
}

// neologdDir 内の neologd-*.csv を読み込み、15フィールドに変換して outPath に書き出す。
// タイムスタンプが新しくなければスキップ。
static bool preprocessNeologdCsvs(const QString& neologdDir,
                                   const QString& outPath,
                                   SharedQueue<QString>* logQueue,
                                   const std::function<void(const QString&)>& liveLog)
{
    QDir dir(neologdDir);
    if (!dir.exists()) {
        if (logQueue)
            logQueue->push("⚠ NEologd ディレクトリが存在しません: " + neologdDir);
        return true; // エラーではない（未設定扱い）
    }

    const QStringList neologdFiles = dir.entryList({"neologd-*.csv"}, QDir::Files, QDir::Name);
    if (neologdFiles.isEmpty()) {
        // 入力が0件の場合、既存の outPath を空で上書き（破壊）しないよう何もせず抜ける。
        // （neologdCsvDir設定はあるがフォルダが空、というケースの保護。既にビルド済みの
        // Neologd.csvがある場合はそれを維持する）
        if (logQueue)
            logQueue->push("⚠ NEologd CSV が見つかりません: " + neologdDir);
        return true;
    }

    // タイムスタンプチェック（入力が出力より新しければ再変換）。
    // 除外対象リスト（.removed）も入力に含めることで、リストだけ更新された場合でも
    // 確実に再変換される（以前は出力の先頭行が15フィールドなら無条件スキップしており、
    // .removed 更新が反映されないバグがあった）。
    QStringList inputPaths;
    for (const QString& f : neologdFiles)
        inputPaths.append(dir.absoluteFilePath(f));
    inputPaths.append(outPath + QStringLiteral(".removed"));
    if (!isRebuildRequired(inputPaths, {outPath}, logQueue)) {
        if (logQueue)
            logQueue->push("✅ NEologd 変換済み → スキップ");
        return true;
    }

    if (liveLog)
        liveLog(QString("🔧 NEologd CSV 生成中…（元データが大きいため数十秒〜数分かかる場合があります）変換: %1ファイル → %2")
                    .arg(neologdFiles.size()).arg(outPath));

    // QSaveFile: 一時ファイルに書き込み、commit()成功時のみ本体を置き換える。
    // 変換中に中断（アプリ強制終了・クラッシュ・ディスク不足等）が起きても
    // 既存のoutPathは無傷のまま残る（以前はQFile::Truncateで即座に既存内容を
    // 消してから書き込んでいたため、変換途中で中断すると0バイトのまま
    // 壊れた状態が残り、かつisRebuildRequired()はタイムスタンプしか見ないため
    // 二度と再生成されないという実害が発生した）。
    QSaveFile outFile(outPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (logQueue)
            logQueue->push("❌ NEologd 出力ファイルを開けません: " + outPath);
        return false;
    }
    QTextStream out(&outFile);
    out.setEncoding(QStringConverter::Utf8);

    // 確定済み除外対象エントリ（outPath + ".removed"）を安定キーで除外する。
    // NEologd元データのバージョンが変わってcost等が変化していても、
    // surface/POS/base_form/reading/pronunciationが一致すれば正しく除去される。
    const QSet<QString> removedKeys = loadRemovedKeys(outPath + QStringLiteral(".removed"));
    if (logQueue && !removedKeys.isEmpty())
        logQueue->push(QString("🧹 除外対象リスト読み込み: %1 件").arg(removedKeys.size()));

    int total = 0, skipped = 0, purged = 0;
    qint64 processed = 0;
    int fileIndex = 0;
    for (const QString& fname : neologdFiles) {
        ++fileIndex;
        QFile inFile(dir.absoluteFilePath(fname));
        if (!inFile.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        QTextStream in(&inFile);
        in.setEncoding(QStringConverter::Utf8);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.isEmpty()) continue;
            ++processed;
            if (liveLog && processed % 100000 == 0) {
                liveLog(QString("  NEologd変換: %1/%2ファイル、%3行処理")
                            .arg(fileIndex).arg(neologdFiles.size()).arg(processed));
            }
            const QString converted = convertNeologdLine(line);
            if (converted.isEmpty()) { ++skipped; continue; }
            if (!removedKeys.isEmpty() && removedKeys.contains(stableEntryKey(converted.split(u',')))) {
                ++purged;
                continue;
            }
            out << converted << '\n';
            ++total;
        }
    }
    out.flush();

    // 入力ファイルは見つかったのに変換後0行になった場合は異常事態（.removedの
    // 誤設定等で全件除去された可能性）。commit()せずに既存outPathを温存し、
    // エラーとして報告する（オリジナルとの差分が正しく生成できた時のみ入れ替える）。
    if (total == 0) {
        outFile.cancelWriting();
        if (logQueue)
            logQueue->push(QString("❌ NEologd 変換結果が0行のため中止（既存の%1は変更していません、フォーマットスキップ%2・対象除外%3）")
                            .arg(outPath).arg(skipped).arg(purged));
        return false;
    }

    if (!outFile.commit()) {
        if (logQueue)
            logQueue->push("❌ NEologd 出力ファイルの確定に失敗しました: " + outPath);
        return false;
    }

    if (logQueue)
        logQueue->push(QString("✅ NEologd 変換完了: %1 行（フォーマットスキップ %2、対象除外 %3）").arg(total).arg(skipped).arg(purged));
    return true;
}

// -----------------------------------------------------------------------
// プリプロセス対象 CSV バックアップ／復元ユーティリティ
// -----------------------------------------------------------------------

// dirPath 直下にある手動CSVバックアップを、元CSVごとに最新1世代だけ残す。
// 対象は「foo.csv.bak_*」「foo.csv.before_*.bak」など、.csv より後ろに
// bak を含むファイルだけ。通常CSVや .removed 等は削除対象にしない。
static void pruneOldCsvBackups(const QString& dirPath,
                               SharedQueue<QString>* logQueue)
{
    QDir dir(dirPath);
    if (!dir.exists()) return;

    QHash<QString, QList<QFileInfo>> groups;
    const QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::NoSymLinks);
    for (const QFileInfo& fi : files) {
        const QString lowerName = fi.fileName().toLower();
        const int csvEnd = lowerName.indexOf(QStringLiteral(".csv"));
        if (csvEnd < 0) continue;

        const int suffixStart = csvEnd + 4;
        const QString suffix = lowerName.mid(suffixStart);
        if (!suffix.contains(QStringLiteral("bak"))) continue;

        const QString originalName = lowerName.left(suffixStart);
        groups[originalName].append(fi);
    }

    int removed = 0;
    int failed = 0;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        QList<QFileInfo>& backups = it.value();
        if (backups.size() <= 1) continue;

        std::sort(backups.begin(), backups.end(), [](const QFileInfo& a, const QFileInfo& b) {
            if (a.lastModified() != b.lastModified())
                return a.lastModified() > b.lastModified();
            return a.fileName() > b.fileName();
        });

        // backups[0] が最新。削除に失敗しても最新ファイルは必ず保持する。
        for (qsizetype i = 1; i < backups.size(); ++i) {
            if (QFile::remove(backups[i].absoluteFilePath()))
                ++removed;
            else
                ++failed;
        }
    }

    if (logQueue && removed > 0)
        logQueue->push(QString("🗑 古いCSVバックアップ削除: %1 ファイル（各CSVの最新1世代を保持）").arg(removed));
    if (logQueue && failed > 0)
        logQueue->push(QString("⚠ 古いCSVバックアップの削除失敗: %1 ファイル").arg(failed));
}

// seedDir 内のプリプロセス対象 CSV を backupDir にコピー
static bool backupSeedCsvs(const QString& seedDir,
                            const QString& backupDir,
                            SharedQueue<QString>* logQueue)
{
    if (!QDir().mkpath(backupDir)) {
        if (logQueue) logQueue->push("❌ バックアップディレクトリ作成失敗: " + backupDir);
        return false;
    }
    QDir dir(seedDir);
    // 現在プリプロセス対象のパターン（今後追加した際もここに足す）
    const QStringList patterns = { "merged_from_neologd-*.csv", "merged_from_unidic*.csv", "naist-jdic.csv" };
    int count = 0;
    for (const QString& pattern : patterns) {
        for (const QString& fname : dir.entryList({pattern}, QDir::Files)) {
            const QString dst = backupDir + "/" + fname;
            QFile::remove(dst);
            if (!QFile::copy(dir.absoluteFilePath(fname), dst)) {
                if (logQueue) logQueue->push("❌ バックアップ失敗: " + fname);
                return false;
            }
            ++count;
        }
    }
    if (logQueue && count > 0)
        logQueue->push(QString("📂 CSV バックアップ: %1 ファイル").arg(count));
    return true;
}

// backupDir の CSV を seedDir に戻してバックアップディレクトリを削除
static void restoreSeedCsvs(const QString& backupDir,
                             const QString& seedDir,
                             SharedQueue<QString>* logQueue)
{
    QDir backup(backupDir);
    if (!backup.exists()) return;

    const QStringList files = backup.entryList({"*.csv"}, QDir::Files);
    int count = 0;
    for (const QString& fname : files) {
        const QString dst = seedDir + "/" + fname;
        QFile::remove(dst);
        if (QFile::copy(backup.absoluteFilePath(fname), dst))
            ++count;
        else if (logQueue)
            logQueue->push("⚠ 復元失敗: " + fname);
    }
    backup.removeRecursively();
    if (logQueue && count > 0)
        logQueue->push(QString("📂 CSV 復元: %1 ファイル").arg(count));
}

// -----------------------------------------------------------------------

// seed ディレクトリ内の指定パターン CSV が13フィールドならその場で15フィールドに変換し、
// 外部辞書由来の lid/rid (fields[1],[2]) を -1 にリセットする。
// 既に15フィールド化済みの行はconvertNeologdLine()が素通しするため、
// 毎回全行を再処理して.removed（除外対象リスト）を確実に反映する。
static bool convertSeedCsvsInPlace(const QString& seedDir,
                                    const QString& pattern,
                                    SharedQueue<QString>* logQueue)
{
    QDir dir(seedDir);
    const QStringList files = dir.entryList({pattern}, QDir::Files, QDir::Name);
    if (files.isEmpty()) return true;

    for (const QString& fname : files) {
        const QString fpath = dir.absoluteFilePath(fname);

        // インプレース変換: 13→15フィールド変換 + lid/rid を -1 にリセット。
        // convertNeologdLine()は既に15フィールドの行をそのまま返す（冪等）ため、
        // 変換済みファイルを毎回再処理しても安全。これにより.removed更新を
        // 都度確実に反映できる（以前は先頭行で変換済み判定して即スキップしており、
        // .removed更新が反映されないバグがあった）。
        {
            if (logQueue)
                logQueue->push("🔧 変換（15F化＋ID正規化）: " + fname);

            // 確定済み除外対象エントリ（fpath + ".removed"）を安定キーで除外する。
            // 元データのバージョンが変わってcost等が変化していても、
            // surface/POS/base_form/reading/pronunciationが一致すれば正しく除去される。
            const QSet<QString> removedKeys = loadRemovedKeys(fpath + QStringLiteral(".removed"));
            if (logQueue && !removedKeys.isEmpty())
                logQueue->push(QString("🧹 除外対象リスト読み込み: %1 (%2 件)").arg(fname).arg(removedKeys.size()));

            QFile inFile(fpath);
            if (!inFile.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            QTextStream in(&inFile);
            in.setEncoding(QStringConverter::Utf8);

            QStringList converted;
            int skipped = 0, purged = 0;
            while (!in.atEnd()) {
                const QString line = in.readLine().trimmed();
                if (line.isEmpty()) continue;
                QString cv = convertNeologdLine(line);
                if (cv.isEmpty()) { ++skipped; continue; }
                // lid/rid（fields[1],[2]）を -1 にリセット
                // 先頭カンマ区切り2箇所だけ置き換え（表層形にカンマが含まれないことを前提）
                {
                    QStringList f = cv.split(u',');
                    if (f.size() >= 3) {
                        f[1] = QStringLiteral("-1");
                        f[2] = QStringLiteral("-1");
                        cv = f.join(u',');
                    }
                }
                if (!removedKeys.isEmpty() && removedKeys.contains(stableEntryKey(cv.split(u',')))) {
                    ++purged;
                    continue;
                }
                converted.append(cv);
            }
            inFile.close();

            // 変換結果が0行なのに元ファイルは存在した（≒中身があった）場合は異常事態。
            // 書き戻さず既存fpathを温存する（正しく差分生成できた時のみ入れ替える方針）。
            if (converted.isEmpty()) {
                if (logQueue)
                    logQueue->push(QString("❌ 変換結果が0行のため中止（既存の%1は変更していません、スキップ%2, 対象除外%3）")
                                    .arg(fname).arg(skipped).arg(purged));
                return false;
            }

            // QSaveFile: 一時ファイルに書いてcommit()成功時のみ本体を置き換える。
            // 中断時に既存fpathを0バイトのまま残さないための対策。
            QSaveFile outFile(fpath);
            if (!outFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
                if (logQueue)
                    logQueue->push("❌ 書き戻し失敗: " + fname);
                return false;
            }
            QTextStream out(&outFile);
            out.setEncoding(QStringConverter::Utf8);
            for (const QString& cv : converted)
                out << cv << '\n';
            out.flush();
            if (!outFile.commit()) {
                if (logQueue)
                    logQueue->push("❌ 書き戻し確定に失敗: " + fname);
                return false;
            }

            if (logQueue)
                logQueue->push(QString("✅ 変換完了: %1 (%2行, スキップ%3, 対象除外%4)")
                                .arg(fname).arg(converted.size()).arg(skipped).arg(purged));
        }
    }
    return true;
}

// -----------------------------------------------------------------------
// MeCab matrix.def コスト補正ユーティリティ
// -----------------------------------------------------------------------

// seed/matrix_adjust.def（タブ区切り: right_prefix TAB left_prefix TAB delta）を読み込み、
// outDir/matrix.def のコストを補正して書き戻す。
// matrix.def.orig をベースに適用するため冪等（dict-gen 再実行後は .orig を削除してから呼ぶこと）。
// 戻り値: false = エラー（ビルド中断推奨）
static bool applyMatrixAdjustments(
    const QString& seedDir,
    const QString& outDir,
    SharedQueue<QString>* logQueue)
{
    const QString adjustPath = seedDir + "/matrix_adjust.def";
    if (!QFile::exists(adjustPath)) return true;

    // 1. matrix_adjust.def を解析
    struct AdjRule {
        QString rightPrefix;  // right-id.def 特徴文字列プレフィックス（左側ノードの右文脈）
        QString leftPrefix;   // left-id.def  特徴文字列プレフィックス（右側ノードの左文脈）
        int delta;
    };
    QVector<AdjRule> rules;
    {
        QFile f(adjustPath);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (logQueue) logQueue->push("❌ matrix_adjust.def を開けません: " + adjustPath);
            return false;
        }
        QTextStream ts(&f);
        ts.setEncoding(QStringConverter::Utf8);
        while (!ts.atEnd()) {
            const QString line = ts.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#')) continue;
            const QStringList parts = line.split('\t');
            if (parts.size() < 3) continue;
            AdjRule rule;
            rule.rightPrefix = parts[0].trimmed();
            rule.leftPrefix  = parts[1].trimmed();
            rule.delta       = parts[2].trimmed().toInt();
            rules.append(rule);
        }
    }
    if (rules.isEmpty()) return true;
    if (logQueue)
        logQueue->push(QString("🔧 matrix_adjust: %1 ルール読み込み").arg(rules.size()));

    // 2. id.def を「特徴文字列 → IDリスト」マップとして読み込む
    auto loadIdDef = [&](const QString& path) -> QHash<QString, QVector<int>> {
        QHash<QString, QVector<int>> map;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return map;
        QTextStream ts(&f);
        ts.setEncoding(QStringConverter::Utf8);
        while (!ts.atEnd()) {
            const QString ln = ts.readLine().trimmed();
            if (ln.isEmpty()) continue;
            const int sp = ln.indexOf(' ');
            if (sp < 0) continue;
            map[ln.mid(sp + 1).trimmed()].append(ln.left(sp).toInt());
        }
        return map;
    };

    const QHash<QString, QVector<int>> rightIdMap = loadIdDef(outDir + "/right-id.def");
    const QHash<QString, QVector<int>> leftIdMap  = loadIdDef(outDir + "/left-id.def");
    if (rightIdMap.isEmpty() || leftIdMap.isEmpty()) {
        if (logQueue) logQueue->push("❌ right-id.def / left-id.def 読み込み失敗");
        return false;
    }

    // 3. ルールのプレフィックスに一致するIDを解決し、補正マップを構築
    //    key = ((quint64)rcAttr << 32) | (quint32)lcAttr
    QHash<quint64, int> patchMap;
    for (const AdjRule& rule : rules) {
        QVector<int> rcList, lcList;
        for (auto it = rightIdMap.cbegin(); it != rightIdMap.cend(); ++it)
            if (it.key().startsWith(rule.rightPrefix))
                rcList.append(it.value());
        for (auto it = leftIdMap.cbegin(); it != leftIdMap.cend(); ++it)
            if (it.key().startsWith(rule.leftPrefix))
                lcList.append(it.value());
        if (logQueue)
            logQueue->push(QString("  rule '%1'→'%2' delta=%3: %4 rc × %5 lc")
                .arg(rule.rightPrefix, rule.leftPrefix)
                .arg(rule.delta).arg(rcList.size()).arg(lcList.size()));
        for (int rc : rcList)
            for (int lc : lcList)
                patchMap[((quint64)(quint32)rc << 32) | (quint32)lc] += rule.delta;
    }
    if (patchMap.isEmpty()) {
        if (logQueue) logQueue->push("⚠ 補正対象エントリが見つかりませんでした");
        return true;
    }

    // 4. matrix.def.orig をベースに読み込む（なければ matrix.def をバックアップ）
    const QString matrixPath     = outDir + "/matrix.def";
    const QString matrixOrigPath = outDir + "/matrix.def.orig";
    if (!QFile::exists(matrixOrigPath)) {
        if (!QFile::copy(matrixPath, matrixOrigPath)) {
            if (logQueue) logQueue->push("❌ matrix.def.orig のコピーに失敗");
            return false;
        }
        if (logQueue) logQueue->push("📋 matrix.def.orig を作成しました");
    }

    if (logQueue) logQueue->push("📖 matrix.def.orig 読み込み中（数秒かかります）...");
    QStringList lines;
    {
        QFile f(matrixOrigPath);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (logQueue) logQueue->push("❌ matrix.def.orig を開けません");
            return false;
        }
        QTextStream ts(&f);
        ts.setEncoding(QStringConverter::Utf8);
        while (!ts.atEnd())
            lines.append(ts.readLine());
    }
    if (logQueue) logQueue->push(QString("📖 matrix.def.orig 読み込み完了: %1 行").arg(lines.size()));

    // 5. マッチするエントリに delta を加算（0行目はヘッダなのでスキップ）
    int patchCount = 0;
    for (int i = 1; i < lines.size(); ++i) {
        if (lines[i].trimmed().isEmpty()) continue;
        const QStringList parts = lines[i].split(' ', Qt::SkipEmptyParts);
        if (parts.size() < 3) continue;
        const int rc   = parts[0].toInt();
        const int lc   = parts[1].toInt();
        const int cost = parts[2].toInt();
        const quint64 key = ((quint64)(quint32)rc << 32) | (quint32)lc;
        auto it = patchMap.constFind(key);
        if (it != patchMap.cend()) {
            lines[i] = QString("%1 %2 %3").arg(rc).arg(lc).arg(cost + it.value());
            ++patchCount;
        }
    }
    if (logQueue)
        logQueue->push(QString("🔧 matrix.def: %1 エントリを補正").arg(patchCount));

    // 6. matrix.def に書き戻し
    if (logQueue) logQueue->push("✏️ matrix.def 書き戻し中...");
    {
        QFile wf(matrixPath);
        if (!wf.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            if (logQueue) logQueue->push("❌ matrix.def の書き込みに失敗");
            return false;
        }
        QTextStream wts(&wf);
        wts.setEncoding(QStringConverter::Utf8);
        for (const QString& ln : lines)
            wts << ln << '\n';
    }

    if (logQueue) logQueue->push("✅ matrix.def 補正完了");
    return true;
}

// -----------------------------------------------------------------------
// MeCab 単語コストの文字長・表層読み限定補正
// -----------------------------------------------------------------------

// dict-gen が生成した outDir/*.csv の一般語へ文字長ボーナスを適用した後、
// seed/word_cost_adjust.def（タブ区切り: surface TAB reading TAB delta）の個別補正を加える。
// *.wordcost.orig を基準に毎回再生成するため、最終インデックスだけを再実行しても二重適用しない。
static bool applyWordCostAdjustments(
    const QString& seedDir,
    const QString& outDir,
    SharedQueue<QString>* logQueue)
{
    const QString adjustPath = seedDir + "/word_cost_adjust.def";
    if (!QFile::exists(adjustPath)) return true;

    struct Rule { QString surface; QString reading; int delta = 0; int matches = 0; };
    QVector<Rule> rules;
    QSet<QString> seen;
    QFile defFile(adjustPath);
    if (!defFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (logQueue) logQueue->push("❌ word_cost_adjust.def を開けません: " + adjustPath);
        return false;
    }
    QTextStream defStream(&defFile);
    defStream.setEncoding(QStringConverter::Utf8);
    int lineNo = 0;
    while (!defStream.atEnd()) {
        ++lineNo;
        const QString line = defStream.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        const QStringList parts = line.split('\t');
        bool deltaOk = false;
        const int delta = parts.size() >= 3 ? parts[2].trimmed().toInt(&deltaOk) : 0;
        const QString surface = parts.value(0).trimmed();
        const QString reading = parts.value(1).trimmed();
        if (parts.size() != 3 || surface.isEmpty() || reading.isEmpty() || !deltaOk) {
            if (logQueue) logQueue->push(QString("❌ word_cost_adjust.def:%1 書式エラー").arg(lineNo));
            return false;
        }
        const QString key = surface + QChar(0x001f) + reading;
        if (seen.contains(key)) {
            if (logQueue) logQueue->push(QString("❌ word_cost_adjust.def:%1 重複ルール: %2/%3")
                                         .arg(lineNo).arg(surface, reading));
            return false;
        }
        seen.insert(key);
        rules.append({ surface, reading, delta, 0 });
    }
    const QFileInfoList csvFiles = QDir(outDir).entryInfoList({ "*.csv" }, QDir::Files, QDir::Name);
    int changedFiles = 0;
    int changedRows = 0;
    int lengthAdjustedRows = 0;
    static const QSet<QString> lengthBonusSubPos = {
        QStringLiteral("一般"), QStringLiteral("サ変接続"),
        QStringLiteral("形容動詞語幹"), QStringLiteral("副詞可能")
    };
    static const QRegularExpression japaneseWord(
        QStringLiteral("^[一-龯々〆ヵヶぁ-んァ-ヶー]+$"));
    for (const QFileInfo& info : csvFiles) {
        const QString csvPath = info.absoluteFilePath();
        const QString originalPath = csvPath + ".wordcost.orig";
        const bool hasOriginal = QFile::exists(originalPath);
        QFile originalFile(hasOriginal ? originalPath : csvPath);
        if (!originalFile.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
        QTextStream originalStream(&originalFile);
        originalStream.setEncoding(QStringConverter::Utf8);
        QStringList outputLines;
        int fileMatches = 0;
        while (!originalStream.atEnd()) {
            QString line = originalStream.readLine();
            QStringList fields = line.split(',', Qt::KeepEmptyParts);
            // surface,left-id,right-id,cost,品詞,品詞細分類...,base,reading,pron,...
            if (fields.size() >= 12) {
                bool costOk = false;
                const int oldCost = fields[3].toInt(&costOk);
                int delta = 0;
                const int surfaceLength = fields[0].size();
                if (costOk && surfaceLength >= 2
                    && fields[4] == QStringLiteral("名詞")
                    && lengthBonusSubPos.contains(fields[5])
                    && japaneseWord.match(fields[0]).hasMatch()) {
                    delta -= qMin(2000, 500 * (surfaceLength - 1));
                    ++lengthAdjustedRows;
                }
                for (Rule& rule : rules) {
                    if (fields[0] != rule.surface || fields[11] != rule.reading) continue;
                    delta += rule.delta;
                    ++rule.matches;
                    break;
                }
                if (costOk && delta != 0) {
                    fields[3] = QString::number(qBound(-32768, oldCost + delta, 32767));
                    line = fields.join(',');
                    ++changedRows;
                    ++fileMatches;
                }
            }
            outputLines.append(line);
        }
        originalFile.close();

        if (fileMatches == 0) continue;
        if (!hasOriginal && !QFile::copy(csvPath, originalPath)) {
            if (logQueue) logQueue->push("❌ 単語コスト基準CSVの保存失敗: " + info.fileName());
            return false;
        }

        QString newText = outputLines.join('\n') + '\n';
        QFile currentFile(csvPath);
        QByteArray currentBytes;
        if (currentFile.open(QIODevice::ReadOnly)) currentBytes = currentFile.readAll();
        currentFile.close(); // Windowsでは開いたままだとQSaveFile::commitの置換が失敗する
        const QByteArray newBytes = newText.toUtf8();
        if (currentBytes == newBytes) continue;

        QSaveFile saveFile(csvPath);
        if (!saveFile.open(QIODevice::WriteOnly) || saveFile.write(newBytes) != newBytes.size()
            || !saveFile.commit()) {
            if (logQueue) logQueue->push("❌ 単語コスト補正CSVの書き込み失敗: " + info.fileName());
            return false;
        }
        ++changedFiles;
    }

    if (logQueue) logQueue->push(QString("🔧 文字長コスト: 2文字=-500 / 3文字=-1000 / 4文字=-1500 / 5文字以上=-2000 (%1行)")
                                 .arg(lengthAdjustedRows));
    for (const Rule& rule : rules) {
        if (rule.matches == 0) {
            if (logQueue) logQueue->push(QString("❌ 単語コスト補正対象なし: %1/%2")
                                         .arg(rule.surface, rule.reading));
            return false;
        }
        if (logQueue) logQueue->push(QString("🔧 単語コスト: %1/%2 %3 (%4行)")
                                     .arg(rule.surface, rule.reading)
                                     .arg(rule.delta >= 0 ? "+" + QString::number(rule.delta)
                                                          : QString::number(rule.delta))
                                     .arg(rule.matches));
    }
    if (logQueue) logQueue->push(QString("✅ 文字長・単語コスト補正完了: %1行 / %2ファイル更新")
                                 .arg(changedRows).arg(changedFiles));
    return true;
}

// -----------------------------------------------------------------------

bool execProcessQt(const QString& processPath,
                   const QStringList& arguments,
                   const QString& execFolder,
                   int* exitCode = nullptr,
                   QString* output = nullptr,
                   std::function<void(const QString&)> logFn = nullptr,
                   const std::atomic<bool>* abortFlag = nullptr);

#include <QFileInfo>
#include <QDir>
#include <QStringList>
#include "SharedQueue.h"  // logQueue 用

#if 1

bool isRebuildRequired(const QStringList& inputPaths, const QStringList& outputPaths, SharedQueue<QString>* logQueue = nullptr)
{
    QFileInfoList inputFiles;

    for (const QString& path : inputPaths) {
        QFileInfo fi(path);
        if (fi.fileName().contains('*') || fi.fileName().contains('?')) {
            // ワイルドカード展開
            QDir dir = QFileInfo(path).absoluteDir();
            QString pattern = QFileInfo(path).fileName();
            QFileInfoList matched = dir.entryInfoList({ pattern }, QDir::Files);
            inputFiles.append(matched);
        } else {
            // 単一ファイルとして追加
            QFileInfo fi(path);
            if (fi.exists())
                inputFiles.append(fi);
        }
    }

    if (inputFiles.isEmpty()) {
        if (logQueue)
            logQueue->push("⚠ 入力ファイルが見つかりません（すべての入力が無効）");
        return true;
    }

    // 最も新しい入力ファイルの更新日時を取得
    QDateTime latestInputTime;
    for (const QFileInfo& fi : inputFiles) {
        if (!latestInputTime.isValid() || fi.lastModified() > latestInputTime)
            latestInputTime = fi.lastModified();
    }

    // 出力ファイルすべてが存在し、入力より新しいことを確認
    for (const QString& path : outputPaths) {
        QFileInfo fi(path);
        if (!fi.exists()) {
            if (logQueue)
                logQueue->push(QString("🔄 出力ファイルが存在しません: %1 → 再ビルド").arg(path));
            return true;
        }
        // 0バイトの出力は明らかに壊れている（中断・失敗の残骸）ため、
        // タイムスタンプが新しくても再ビルド対象にする。
        if (fi.size() == 0) {
            if (logQueue)
                logQueue->push(QString("🔄 出力ファイルが空(0バイト): %1 → 再ビルド").arg(path));
            return true;
        }
        if (fi.lastModified() < latestInputTime) {
            if (logQueue)
                logQueue->push(QString("🔄 出力が古い: %1 → 再ビルド").arg(path));
            return true;
        }
    }

    if (logQueue)
        logQueue->push("✅ 入力・出力のタイムスタンプチェック OK → 再ビルド不要");
    return false;
}

#else

bool isRebuildRequired(const QString& seedDir, const QStringList& sourcePatterns, const QStringList& targetFiles, SharedQueue<QString>* logQueue = nullptr)
{
    QDir dir(seedDir);
    QFileInfoList sourceFiles;

    for (const QString& pattern : sourcePatterns) {
        QFileInfoList matched = dir.entryInfoList({ pattern }, QDir::Files);
        sourceFiles.append(matched);
    }

    if (sourceFiles.isEmpty()) {
        if (logQueue)
            logQueue->push(QString("⚠ 入力ファイル（%1）が見つかりません").arg(sourcePatterns.join(", ")));
        return true;  // ソースがないなら再ビルド（エラー扱いでもよい）
    }

    // 最も新しい入力ファイルのタイムスタンプ
    QDateTime latestSourceTime;
    for (const QFileInfo& src : sourceFiles) {
        if (!latestSourceTime.isValid() || src.lastModified() > latestSourceTime)
            latestSourceTime = src.lastModified();
    }

    // 出力ファイルがすべて存在し、かつ更新日時がソースより新しければ再ビルド不要
    for (const QString& targetFileName : targetFiles) {
        QFileInfo targetFile(seedDir + "/" + targetFileName);
        if (!targetFile.exists()) {
            if (logQueue)
                logQueue->push(QString("🔄 出力ファイルが存在しません: %1 → 再ビルド").arg(targetFileName));
            return true;
        }
        if (targetFile.lastModified() < latestSourceTime) {
            if (logQueue)
                logQueue->push(QString("🔄 出力が古い: %1 → %2 → 再ビルド").arg(targetFileName, targetFile.lastModified().toString()));
            return true;
        }
    }

    if (logQueue)
        logQueue->push("✅ 入力・出力のタイムスタンプチェック OK → 再ビルド不要");

    return false;
}
#endif

// mecab-dict-index の出力からフォーマットエラーを解析してログ出力する
// エラー形式例: "reading .\addWord.csv ...dictionary.cpp(316) [n == 5] format error:"
static void parseDictIndexErrors(const QString& output,
                                  std::function<void(const QString&)> logFn)
{
    const QStringList lines = output.split('\n');
    QString currentFile;
    bool foundAny = false;

    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();

        // "reading .\filename.csv" でカレントファイル追跡
        {
            int idx = line.indexOf("reading .\\");
            if (idx < 0) idx = line.indexOf("reading ./");
            if (idx >= 0) {
                int start = idx + 10; // len("reading .\") == 10
                int end = line.indexOf(' ', start);
                if (end < 0) end = line.size();
                QString fname = line.mid(start, end - start);
                if (fname.endsWith("...")) fname.chop(3);
                fname = fname.trimmed();
                if (!fname.isEmpty())
                    currentFile = fname;
            }
        }

        // "format error:" を含む行を検出
        if (line.contains("format error:")) {
            foundAny = true;
            const QString fname = currentFile.isEmpty() ? QStringLiteral("不明") : currentFile;
            // "[n == N]" などの詳細を抽出
            QString detail;
            int lb = line.indexOf('[');
            int rb = line.indexOf(']', lb);
            if (lb >= 0 && rb > lb)
                detail = line.mid(lb + 1, rb - lb - 1);

            QString msg = QStringLiteral("❌ CSVフォーマットエラー: ") + fname;
            if (!detail.isEmpty())
                msg += QStringLiteral("  [") + detail + QStringLiteral("]");
            logFn(msg);
        }
    }

    if (foundAny)
        logFn(QStringLiteral("   → 該当ファイルのフィールド数・TAB・CRLFを確認してください"));
}

// dict-index 失敗後に呼ぶ CSV 行レベル診断
// 各ファイルを走査して不正行を「ファイル名:行番号: 理由: <内容>」形式で報告する
// 最大 maxErrors 件で打ち切り（フラッド防止）
static void diagnoseSeedCsvErrors(const QString& seedDir,
                                   std::function<void(const QString&)> logFn,
                                   int maxErrors = 20)
{
    QDir dir(seedDir);
    const QStringList csvFiles = dir.entryList({"*.csv"}, QDir::Files, QDir::Name);

    int errorCount = 0;
    bool truncated = false;

    for (const QString& fileName : csvFiles) {
        if (truncated) break;
        QFile file(dir.absoluteFilePath(fileName));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;

        QTextStream in(&file);
        in.setEncoding(QStringConverter::Utf8);
        int lineNo = 0;

        while (!in.atEnd()) {
            const QString line = in.readLine();
            ++lineNo;

            // スキップ: コメント・無効化行（先頭 x）
            const QString t = line.trimmed();
            if (t.startsWith('#') || t.startsWith('x'))
                continue;

            // 空行（LFのみ）チェック — 従来は無条件スキップしていたが、
            // mecab-dict-index はファイル途中・末尾の空行を format error として拒否するため、
            // ここで検出しないと「ビルド失敗したのに診断は問題なし」という食い違いが起きる
            if (t.isEmpty()) {
                logFn(QString("  %1:%2: 空行（LFのみ）: mecab-dict-indexがフォーマットエラーで失敗する原因になります").arg(fileName).arg(lineNo));
                ++errorCount;
                if (errorCount >= maxErrors) {
                    truncated = true;
                    break;
                }
                continue;
            }

            QString reason;

            // CRLF残存チェック（readLine後でも \r が残る場合）
            if (line.endsWith('\r')) {
                reason = "CRLF改行（\\r残存）";
            }
            // タブ混入チェック
            else if (t.contains('\t')) {
                reason = "タブ文字混入";
            }
            // フィールド数チェック（最低13列必要）
            else {
                const int n = t.count(',') + 1;
                if (n < 13)
                    reason = QString("フィールド数不足 (%1列、最低13必要)").arg(n);
            }

            if (!reason.isEmpty()) {
                const QString preview = t.left(70) + (t.size() > 70 ? "…" : "");
                logFn(QString("  %1:%2: %3: %4").arg(fileName).arg(lineNo).arg(reason, preview));
                ++errorCount;
                if (errorCount >= maxErrors) {
                    truncated = true;
                    break;
                }
            }
        }
    }

    if (errorCount == 0) {
        logFn("  ℹ CSVフォーマット診断: 明らかな不正行は見つかりませんでした");
    } else {
        if (truncated)
            logFn(QString("  ... (%1件以上のエラー、表示を打ち切りました)").arg(maxErrors));
        logFn(QString("  合計 %1 件の問題行を検出").arg(errorCount));
    }
}

bool BuildSysDicThread::checkSeedCsvs(const QString& seedDir)
{
    QDir dir(seedDir);
    const QStringList csvFiles = dir.entryList({"*.csv"}, QDir::Files);

    for (const QString& fileName : csvFiles) {
        const QString filePath = dir.absoluteFilePath(fileName);
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly))
            continue;

        QByteArray content = file.readAll();
        file.close();

        bool modified = false;

        // CRLF → LF 自動修正
        if (content.contains("\r\n")) {
            content.replace("\r\n", "\n");
            modified = true;
            emit logMessage(QString("⚠ CRLF→LF 自動修正: %1").arg(fileName));
        }

        // 末尾空行除去
        while (content.endsWith("\n\n")) {
            content.chop(1);
            modified = true;
        }

        if (modified) {
            QFile fw(filePath);
            if (fw.open(QIODevice::WriteOnly)) {
                fw.write(content);
                fw.close();
            }
        }
    }

    return true;
}

bool isDictRebuildRequired()
{
    const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
    if (workDir.isEmpty()) return false;
    const QString seedDir = workDir + "\\seed";
    const QString outDir  = workDir + "\\final";

    // seed フォルダ（CSV/コーパス等、辞書ビルドの元データ一式）が存在しない、または
    // CSV が1つも無い場合は、辞書ビルド機能自体が未設定（Release配布物はseedを含まない
    // 構成のため通常はこちら）。isRebuildRequired() は「入力が1つも見つからない→
    // true（要リビルド）」と判定するため、ここで弾かないと seed が無いだけなのに
    // 起動のたびに「辞書をビルドしますか？」と聞いてきてしまう（誤ってYesを押すと
    // 存在しないCSVからのビルドを試みて失敗する）。
    QDir seedDirCheck(seedDir);
    if (!seedDirCheck.exists() || seedDirCheck.entryInfoList({ "*.csv" }, QDir::Files).isEmpty())
        return false;

    // 通常のCSV・コーパスが sys.dic より新しければリビルド必要。
    // ai_output_dict.csv と autocorpus*.txt は、読み上げや誤読レポート確認中に
    // 自動追記される蓄積ファイルである。これらを起動時チェックへ含めると、
    // 正常な自動収集のたびに毎回ビルドを要求してしまうため通知対象から外す。
    // 手動で辞書ビルドした際の取り込み・学習対象からは外していない。
    QStringList inputs = { seedDir + "/matrix_adjust.def" };
    for (const QFileInfo& fi : QDir(seedDir).entryInfoList({ "*.csv" }, QDir::Files)) {
        if (fi.fileName().compare(QStringLiteral("ai_output_dict.csv"), Qt::CaseInsensitive) != 0)
            inputs.append(fi.absoluteFilePath());
    }
    // corpus_large が存在する場合、実行時は corpus のコスト学習をスキップする（run() 内の
    // corpusLargeDone 分岐と同じ判定）ため、チェック対象も実際に使われる方だけに合わせる。
    if (QFile::exists(seedDir + "/corpus_large"))
        inputs << (seedDir + "/corpus_large");
    else
        inputs << (seedDir + "/corpus");
    // 手動管理の mycorpus*.txt は全部対象にする。自動蓄積の autocorpus*.txt は
    // 上記方針により起動時通知から除外する。
	for (const QFileInfo& fi : QDir(seedDir).entryInfoList({ "mycorpus*.txt" }, QDir::Files))
        inputs.append(fi.absoluteFilePath());
    return isRebuildRequired(inputs, { outDir + "/sys.dic", outDir + "/matrix.bin" });
}

// corpus_large が前回チェックポイント時点から変更（サイズ変化）されているか判定する
// （起動時の「辞書をビルドしますか？」確認ダイアログで、通常ビルドではなく
// 強制フルリビルド（Ctrl+Alt）を勧めるメッセージを出し分けるために使う）。
//
// run() 内の学習ループでは、corpus_large のサイズがチェックポイント記録値と
// 食い違うと「先頭から再開」または「チャンクNまで一致」というログだけ出して、
// resumeOffset は 0 のまま（＝古い model ファイルが残っていればそれを土台に
// 学習を続けてしまう）という挙動になっており、変更内容によっては学習結果に
// 変更前後の内容が中途半端に混ざるおそれがある。ユーザーには先に気付いてもらい、
// 強制フルリビルドを選んでもらうのが安全。
bool isCorpusLargeChangedSinceCheckpoint()
{
    const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
    if (workDir.isEmpty()) return false;
    const QString seedDir = workDir + "\\seed";
    const QString largePath      = seedDir + "/corpus_large";
    const QString checkpointIni  = seedDir + "/corpus_large_checkpoint.ini";
    if (!QFile::exists(largePath) || !QFile::exists(checkpointIni)) return false;

    QSettings cp(checkpointIni, QSettings::IniFormat);
    const qint64 savedSize   = cp.value("corpus_large_size", 0).toLongLong();
    const qint64 currentSize = QFileInfo(largePath).size();
    return savedSize != 0 && savedSize != currentSize;
}

BuildSysDicThread::BuildSysDicThread(QObject* parent)
    : QThread(parent) {}

void BuildSysDicThread::run() {
    const auto& mecabExe = ProfileManager::instance().settings().mecab.mecabPath;
    const QString workDir = ProfileManager::instance().settings().mecab.systemDictionaryBuildFolder;
    const QString seedDir = workDir + "\\seed";
    const QString outDir =  workDir + "\\final";

    // 通常の多重起動は許可するが、辞書ビルド同士はプロセス間で1つに制限する。
    // スタック上で保持するため、run()内のどのreturn経路でも自動解放される。
    QLockFile buildLock(QDir(workDir).filePath(QStringLiteral(".qtmecabon2-dict-build.lock")));
    buildLock.setStaleLockTime(30000);
    if (!buildLock.tryLock(0)) {
        emit logMessage(QStringLiteral("❌ 別のqtMecabon2が辞書ビルド中です。完了後に再実行してください。"));
        emit buildFinished(false);
        return;
    }

    const QString currentSysDic = QDir(outDir).filePath(QStringLiteral("sys.dic"));
    QString lockError;
    if (!canOpenDictionaryExclusively(currentSysDic, &lockError)) {
        emit logMessage(QStringLiteral("❌ sys.dicが別のインスタンスで使用中のため、辞書ビルドを開始できません。"));
        emit logMessage(QStringLiteral("   読み上げ・解析を停止するか、他のqtMecabon2を終了してから再実行してください。"));
        emit logMessage(QStringLiteral("   %1 (%2)").arg(currentSysDic, lockError));
        emit buildFinished(false);
        return;
    }

	QFileInfo exeInfo(mecabExe);
	const QString mecabDir = exeInfo.absolutePath();

	const QString dictIndexExe = mecabDir + "/mecab-dict-index.exe";
	const QString costTrainExe = mecabDir + "/mecab-cost-train.exe";
	const QString dictGenExe  = mecabDir + "/mecab-dict-gen.exe";

	QFile::remove(seedDir + rebuildFlagPath);

    int exitCode = 0;

    // ローカルログキュー + drain ヘルパー（ヘルパー関数の出力を logMessage で送出）
    SharedQueue<QString> localLog;
    auto drainLog = [&]() {
        QString m;
        while (localLog.tryPop(m, 0))
            emit logMessage(m.trimmed());
    };
    // execProcessQt へ渡すログコールバック（プロセス出力を buildLogEdit_ に直接送出）
    auto buildLog = [this](const QString& m){ emit logMessage(m); };

    // 最終インデックスのみ再実行モード（VoiceVoxロック解除後のリトライ用）
    if (finalIndexOnly_) {
        emit logMessage("🔧 最終インデックス更新（リトライ）...");
        execProcessQt(dictIndexExe, { "-f", "utf-8", "-t", "utf-8" }, outDir, &exitCode, nullptr, buildLog);
        if (exitCode != 0) {
            emit logMessage(QString("❌ 最終インデックス更新失敗: exitCode=%1").arg(exitCode));
			// 最終段だけを繰り返しても入力CSVや生成済みCSVの不整合は直らない。
			// 専用リトライが失敗したらフラグを解除し、次回の手動実行を通常ビルドへ戻す。
			auto& settings = ProfileManager::instance().settings();
			settings.oper.needDictIndexRetry = false;
			ProfileManager::instance().save();
			emit logMessage("ℹ 最終インデックスのみのリトライを解除しました。次回は通常ビルドを実行します。");
            emit buildFinished(false);
        } else {
            emit logMessage("✅ 最終インデックス更新完了");
            emit buildFinished(true);
        }
        return;
    }

#if 0

//    InfoWindow* info = InfoWindow::instance();

    // 実行ファイルの存在チェック
    QStringList missing;
    if (!QFile::exists(dictIndexExe)) missing << dictIndexExe;
    if (!QFile::exists(costTrainExe)) missing << costTrainExe;
    if (!QFile::exists(dictGenExe))   missing << dictGenExe;

    if (!missing.isEmpty()) {
		logQueue.push(QString("エラー: 以下の実行ファイルが見つかりません："));
        for (const QString& f : missing)
			logQueue.push(QString("  " + f));
		logQueue.push("\r\n");
		emit buildFinished(false);
        return;
    }
#endif

    // プリプロセス対象 CSV をバックアップ（成功・失敗どちらのパスでも run() 終了時に復元）
    const QString csvBackupDir = seedDir + "/_csv_backup";
    if (!backupSeedCsvs(seedDir, csvBackupDir, &localLog)) {
        drainLog();
        emit logMessage("❌ CSV バックアップに失敗しました");
        emit buildFinished(false);
        return;
    }
    drainLog();
    auto csvRestoreGuard = qScopeGuard([&]() {
        restoreSeedCsvs(csvBackupDir, seedDir, &localLog);
        // 一時バックアップの復元・削除が完了してから、手動バックアップを整理する。
        // seed と final の双方で、元CSVごとに最新1世代だけを残す。
        pruneOldCsvBackups(seedDir, &localLog);
        pruneOldCsvBackups(outDir, &localLog);
        QString m;
        while (localLog.tryPop(m, 0))
            emit logMessage(m.trimmed());
    });

    // NEologd CSV 前処理（13フィールド → 15フィールド変換）
    {
        // ① neologdCsvDir 設定があれば外部ソースから変換して seed/Neologd.csv に出力
        const QString neologdSrcDir = ProfileManager::instance().settings().mecab.neologdCsvDir;
        if (!neologdSrcDir.isEmpty()) {
            const QString neologdOutPath = seedDir + "/Neologd.csv";
            if (!preprocessNeologdCsvs(neologdSrcDir, neologdOutPath, &localLog,
                                       [this](const QString& message) {
                                           emit logMessage(message);
                                       })) {
                drainLog();
                emit logMessage("❌ NEologd 変換に失敗しました");
                emit buildFinished(false);
                return;
            }
            drainLog();
        }

        // ② seed ディレクトリに直接置かれた merged_from_neologd-*.csv をインプレース変換
        //    （15F化 + lid/rid を -1 にリセット）
        if (!convertSeedCsvsInPlace(seedDir, "merged_from_neologd-*.csv", &localLog)) {
            drainLog();
            emit logMessage("❌ seed 内 NEologd CSV 変換に失敗しました");
            emit buildFinished(false);
            return;
        }
        drainLog();

    }

    emit logMessage("=== コーパス整理 ===");
    if (!stripUtf8BomFromCorpusInputs(seedDir, &localLog)) {
        drainLog();
        emit logMessage("❌ コーパスのUTF-8 BOM除去に失敗しました");
        emit buildFinished(false);
        return;
    }
    if (!compactUserCorpora(seedDir, &localLog)) {
        drainLog();
        emit logMessage("❌ コーパス整理に失敗しました");
        emit buildFinished(false);
        return;
    }
    drainLog();

	emit logMessage("🔧 MeCab 辞書ビルドを開始します…");
//	if (isRebuildRequired(seedDir, { "*.csv", "matrix.def" }, { "sys.dic", "matrix.bin", "char.bin" }, &localLog)) {
	if (fullBuild_ || isRebuildRequired({ seedDir+"/*.csv", seedDir+"/matrix.def" }, { outDir+"/sys.dic", outDir+"/matrix.bin", outDir+"/char.bin" }, &localLog)) {
        drainLog();
		emit logMessage("=== 初期辞書インデックス生成 ===");
		QString dictIndexOut;
		execProcessQt(dictIndexExe,
					  { "-f", "utf-8", "-t", "utf-8",
					    "--model=mecab-ipadic-2.7.0-20070801U8.model" },
					  seedDir,
					  &exitCode, &dictIndexOut, buildLog, &m_abort);
		if (m_abort) { emit logMessage("⛔ ビルドを中断しました"); emit buildFinished(false); return; }
		if (exitCode != 0) {
			emit logMessage(QString("❌ 初期辞書インデックス生成に失敗しました (exitCode=%1)").arg(exitCode));
			parseDictIndexErrors(dictIndexOut, buildLog);
			emit logMessage("--- CSV診断 ---");
			diagnoseSeedCsvErrors(seedDir, buildLog);
			emit buildFinished(false);
			return;
		}
		// mecab-dict-index が生成する作業用 model は段階学習の入力には使わない。
		// 各段階はIPADICまたは直前段階の固定モデルから開始する。
		QFile::remove(seedDir + "/model");
	}
    drainLog();
	const QString workModel  = seedDir + "/model";
	const QString largeModel = seedDir + "/model_corpus_large";
	const QString myModel    = seedDir + "/model_mycorpus";
	const QString autoModel  = seedDir + "/model_autocorpus";
	const QString baseModel  = seedDir + "/mecab-ipadic-2.7.0-20070801U8.model";

	const QString largeCorpus = QFile::exists(seedDir + "/corpus_large")
		? seedDir + "/corpus_large" : seedDir + "/corpus";
	QStringList commonInputs = { baseModel, seedDir + "/*.csv", seedDir + "/matrix.def" };
	QStringList largeInputs = commonInputs;
	largeInputs << largeCorpus;
	QStringList myInputs = { largeModel };
	QStringList autoInputs = { myModel };
	const QFileInfoList myCorpusFiles = QDir(seedDir).entryInfoList(
		{ "mycorpus*.txt" }, QDir::Files, QDir::Name);
	const QFileInfoList autoCorpusFiles = QDir(seedDir).entryInfoList(
		{ "autocorpus*.txt" }, QDir::Files, QDir::Name);
	for (const QFileInfo& fi : myCorpusFiles) myInputs << fi.absoluteFilePath();
	for (const QFileInfo& fi : autoCorpusFiles) autoInputs << fi.absoluteFilePath();
	QStringList localOnlyInputs = { baseModel };
	for (const QFileInfo& fi : myCorpusFiles) localOnlyInputs << fi.absoluteFilePath();
	for (const QFileInfo& fi : autoCorpusFiles) localOnlyInputs << fi.absoluteFilePath();

	// ファイル削除も検出できるよう、段階ごとの入力一覧を署名化する。
	// CSVは前処理・復元で更新日時が変わり得るため内容を、巨大コーパスはサイズと更新日時を使う。
	auto stageSignature = [&](const QStringList& inputSpecs) -> QString {
		QStringList paths;
		for (const QString& spec : inputSpecs) {
			if (spec.contains('*') || spec.contains('?')) {
				const QFileInfo si(spec);
				const QDir dir(si.absolutePath());
				for (const QFileInfo& fi : dir.entryInfoList({ si.fileName() }, QDir::Files, QDir::Name))
					paths << fi.absoluteFilePath();
			} else {
				paths << QFileInfo(spec).absoluteFilePath();
			}
		}
		paths.removeDuplicates();
		paths.sort(Qt::CaseInsensitive);
		QCryptographicHash hash(QCryptographicHash::Sha256);
		for (const QString& path : paths) {
			const QFileInfo fi(path);
			hash.addData(path.toUtf8());
			if (!fi.exists()) { hash.addData("<missing>"); continue; }
			if (fi.suffix().compare("csv", Qt::CaseInsensitive) == 0) {
				QFile f(path);
				if (f.open(QIODevice::ReadOnly)) {
					while (!f.atEnd()) hash.addData(f.read(1024 * 1024));
				}
			} else {
				hash.addData(QByteArray::number(fi.size()));
				hash.addData(QByteArray::number(fi.lastModified().toMSecsSinceEpoch()));
			}
		}
		return QString::fromLatin1(hash.result().toHex());
	};
	QSettings stageState(seedDir + "/model_stages.ini", QSettings::IniFormat);
	const QString largeSignature = stageSignature(largeInputs);
	const QString mySignature = stageSignature(myInputs);
	const QString autoSignature = stageSignature(autoInputs);
	const QString localOnlySignature = stageSignature(localOnlyInputs);
	const bool hasBaseCorpus = QFile::exists(seedDir + "/corpus_large")
	                        || QFile::exists(seedDir + "/corpus");
	bool hasLocalOnlyCorpus = false;
	for (const QFileInfo& fi : myCorpusFiles)
		if (fi.size() > 0) { hasLocalOnlyCorpus = true; break; }
	if (!hasLocalOnlyCorpus) {
		for (const QFileInfo& fi : autoCorpusFiles)
			if (fi.size() > 0) { hasLocalOnlyCorpus = true; break; }
	}
	bool rebuildLarge = forceCorpusLargeRebuild_ || !QFile::exists(largeModel)
		|| stageState.value("corpus/signature").toString() != largeSignature;
	bool rebuildMy = rebuildLarge || !QFile::exists(myModel)
		|| stageState.value("mycorpus/signature").toString() != mySignature;
	bool rebuildAuto = rebuildMy || !QFile::exists(autoModel)
		|| stageState.value("autocorpus/signature").toString() != autoSignature;

	// 公開配布物には基礎コーパスも派生モデルも同梱しない。
	// mycorpus/autocorpusも無ければIPADIC基準モデルをそのまま使い、どちらかが
	// ローカルで生成された後は IPADIC -> mycorpus -> autocorpus の順で直接学習する。
	if (!hasBaseCorpus) {
		rebuildLarge = false;
		rebuildMy = false;
		rebuildAuto = hasLocalOnlyCorpus
			&& (forceCorpusLargeRebuild_ || !QFile::exists(autoModel)
			    || stageState.value("local/signature").toString() != localOnlySignature);
		if (hasLocalOnlyCorpus) {
			if (rebuildAuto)
				emit logMessage("🔄 基礎コーパスなし: IPADICからmycorpus/autocorpusを直接学習します。");
			else
				emit logMessage("⏭ 基礎コーパスなし: 既存のローカル学習モデルを使用します。");
		} else {
			emit logMessage("⏭ コーパスが無いため、IPADIC基準モデルを使用します。");
		}
	}

	auto restoreStageModel = [&](const QString& stageModel) -> bool {
		QFile::remove(workModel);
		if (!QFile::copy(stageModel, workModel)) {
			emit logMessage("❌ 段階モデルを復元できません: " + stageModel);
			return false;
		}
		return true;
	};
	auto saveStageModel = [&](const QString& stageModel) -> bool {
		QFile::remove(stageModel);
		if (!QFile::copy(workModel, stageModel)) {
			emit logMessage("❌ 段階モデルを保存できません: " + stageModel);
			return false;
		}
		return true;
	};

	if (rebuildLarge || rebuildMy || rebuildAuto) {
        drainLog();
		emit logMessage("=== コスト学習 ===");

		// cost-train を実行するヘルパーラムダ
		// corpusFile: seedDir からの相対パス
		// noEpsRetry=true の場合、exit3 でも eps リトライせず即返却（チャンク縮小に委ねる）
		// 戻り値: true=成功(exit0), false=失敗/中断
		QSet<QString> globalReportedVirtualNodes;  // 全corpus通算で報告済みのfeature（重複抑制）
		auto runCostTrain = [&](const QString& corpusFile, bool noEpsRetry = false) -> bool {
			// 許容誤差: 初期値から段階的に緩める
			static const QStringList epsilons = { "1e-2", "5e-2", "1e-1", "5e-1", "1e0" };
			for (const QString& eps : epsilons) {
				QStringList costArgs = { "-p", "2", "-c", "1.0", "-f", "3", "-e", eps,
				                         corpusFile, "model" };
				// model が存在すればそれを継続学習、なければ IPADIC から開始
				const QString oldModel = QFile::exists(seedDir + "/model")
				    ? "model"
				    : "mecab-ipadic-2.7.0-20070801U8.model";
				costArgs.prepend("--old-model=" + oldModel);
				emit logMessage(QString("  cost-train (eps=%1) ...").arg(eps));
				QString costTrainOutput;
				execProcessQt(costTrainExe, costArgs, seedDir, &exitCode, &costTrainOutput, buildLog, &m_abort);
				if (m_abort) return false;

				if (costTrainOutput.contains("adding virtual node:")) {
					drainLog();
					// 2回目以降は同じfeatureを報告しない（全corpus通算で重複抑制）
					const QStringList allLines = costTrainOutput.split('\n', Qt::SkipEmptyParts);
					QSet<QString> uniqueFeatures;
					for (const QString& ln : allLines) {
						const QString marker = "adding virtual node:";
						const int markerPos = ln.lastIndexOf(marker);
						if (markerPos < 0) continue;
						// cost-train の進捗表示（"... 5200..." 等）が同じ行の前方へ
						// 連結されることがあるため、行頭ではなく最後の marker 以降を採用する。
						const QString feature = ln.mid(markerPos + marker.length()).trimmed();
						if (feature.isEmpty()) continue;
						if (!globalReportedVirtualNodes.contains(feature)) {
							globalReportedVirtualNodes.insert(feature);
							uniqueFeatures.insert(feature);
						}
						if (m_abort) break;
					}
					if (!uniqueFeatures.isEmpty()) {
						emit logMessage("コスト学習中止: コーパスに辞書未登録の語彙（adding virtual node）が検出されました。");
						emit logMessage("辞書CSVまたはコーパスを修正してから再ビルドしてください。");
						for (const QString& feat : uniqueFeatures)
							emit logMessage("  adding virtual node: " + feat);
					}
					// corpus を1回スキャンして全unique featureを一括検索
					if (!m_abort && !uniqueFeatures.isEmpty()) {
						const QStringList corpusPaths = { seedDir + "/corpus", seedDir + "/corpus_large" };
						QSet<QString> remaining = uniqueFeatures;
						for (const QString& corpusPath : corpusPaths) {
							if (m_abort || remaining.isEmpty()) break;
							QFile corpusFile(corpusPath);
							if (!corpusFile.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
							QTextStream in(&corpusFile);
							in.setEncoding(QStringConverter::Utf8);
							int lineNo = 0;
							while (!in.atEnd() && !remaining.isEmpty()) {
								if (m_abort) break;
								++lineNo;
								const QString cline = in.readLine();
								const int tab = cline.indexOf('\t');
								if (tab <= 0) continue;
								const QString feat = cline.mid(tab + 1).trimmed();
								if (remaining.contains(feat)) {
									emit logMessage(corpusPath);
									emit logMessage(QString("  [%1] %2").arg(lineNo).arg(cline));
									remaining.remove(feat);
								}
							}
						}
						for (const QString& notFound : remaining)
							emit logMessage(QString("  （corpus内で該当行を特定できませんでした: %1）").arg(notFound));
					}
					exitCode = -1;
					return false;
				}
				if (exitCode == 0) return true;
				// exit3以外の失敗は即中断
				if (exitCode != 3) return false;
				// チャンク縮小に委ねる場合は eps リトライしない
				if (noEpsRetry) return false;
				int nextIdx = epsilons.indexOf(eps) + 1;
				if (nextIdx < epsilons.size())
					emit logMessage(QString("  収束せず(exit3): 許容誤差を %1 → %2 に緩めてリトライ").arg(eps, epsilons[nextIdx]));
				else
					emit logMessage(QString("  収束せず(exit3): 全ての許容誤差で収束しませんでした"));
			}
			return false;  // 全eps試しても収束せず
		};

		if (!hasBaseCorpus) {
			// 公開初期状態からユーザー用コーパスだけが生成された場合の経路。
			// 作業modelが無ければrunCostTrainがIPADIC基準モデルから開始する。
			QFile::remove(workModel);
			for (const QFileInfo& fi : myCorpusFiles) {
				if (fi.size() <= 0) continue;
				emit logMessage(QString("mycorpusをIPADICから学習: %1").arg(fi.fileName()));
				if (!runCostTrain(fi.fileName())) { emit buildFinished(false); return; }
				if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
			}
			for (const QFileInfo& fi : autoCorpusFiles) {
				if (fi.size() <= 0) continue;
				emit logMessage(QString("autocorpusを継続学習: %1").arg(fi.fileName()));
				if (!runCostTrain(fi.fileName())) { emit buildFinished(false); return; }
				if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
			}
			if (!QFile::exists(workModel) || !saveStageModel(autoModel)) {
				emit buildFinished(false);
				return;
			}
			stageState.setValue("local/signature", localOnlySignature);
			stageState.sync();
			emit logMessage("✅ ローカルコーパス学習モデル保存: model_autocorpus");
		} else {
		if (rebuildLarge) {
			QFile::remove(workModel);
			emit logMessage("🔄 corpus段階をIPADICモデルから再学習");

		// corpus_large があればチャンク分割して順次学習
		const QString largePath = seedDir + "/corpus_large";
		if (QFile::exists(largePath)) {
			const QString chunkTmp        = seedDir + "/corpus_chunk_tmp";
			const QString checkpointIni   = seedDir + "/corpus_large_checkpoint.ini";
			const QString checkpointModel = seedDir + "/model_checkpoint";
			// コーパス・辞書CSV・基準モデルのどれかが変わったチェックポイントは再利用しない。
			QSettings checkpointState(checkpointIni, QSettings::IniFormat);
			const bool checkpointInputStale = QFile::exists(checkpointModel)
				&& checkpointState.value("stage_signature").toString() != largeSignature;

			// 強制フルリビルド指定時はチェックポイントを破棄（サイズ一致による誤スキップを防ぐ）
			if ((forceCorpusLargeRebuild_ || checkpointInputStale)
				&& (QFile::exists(checkpointIni) || QFile::exists(checkpointModel))) {
				QFile::remove(checkpointIni);
				QFile::remove(checkpointModel);
				emit logMessage("🔄 corpus_large チェックポイントを破棄して最初から学習");
			}

			// チェックポイント確認
			qint64 resumeOffset  = 0;
			int    resumeChunkNo = 0;
			const qint64 largeFileSize = QFileInfo(largePath).size();
			{
				QSettings cp(checkpointIni, QSettings::IniFormat);
				const qint64 savedSize = cp.value("corpus_large_size", 0).toLongLong();
				if (savedSize != largeFileSize) {
					// ファイルサイズ変化 → チャンクハッシュで変化点を特定してログ表示
					if (savedSize != 0 && QFile::exists(checkpointModel)) {
						const int cpChunkNo  = cp.value("chunk_no", 0).toInt();
						const int cpChunkSz  = cp.value("chunk_size", 200000).toInt();
						// corpus_large を先頭から cpChunkNo チャンク分スキャンしてハッシュ確認
						QFile scanFile(largePath);
						scanFile.open(QIODevice::ReadOnly | QIODevice::Text);
						QTextStream scanIn(&scanFile);
						int changedAt = -1;
						for (int ci = 1; ci <= cpChunkNo; ++ci) {
							QCryptographicHash hasher(QCryptographicHash::Md5);
							int linesRead = 0;
							while (linesRead < cpChunkSz && !scanIn.atEnd()) {
								const QString ln = scanIn.readLine();
								hasher.addData((ln + '\n').toUtf8());
								++linesRead;
							}
							const QString curHash = hasher.result().toHex();
							const QString savedHash = cp.value(QString("chunk_hash_%1").arg(ci), "").toString();
							if (curHash != savedHash) {
								changedAt = ci;
								break;
							}
						}
						if (changedAt == -1)
							emit logMessage(QString("ℹ corpus_large サイズ変化（チャンク %1 以降が追加/変更）→ チェックポイントから再開").arg(cpChunkNo + 1));
						else
							emit logMessage(QString("⚠ corpus_large チャンク %1 が変更されました（チェックポイント: chunk %2）→ 先頭から再開").arg(changedAt).arg(cpChunkNo));
					}
				} else if (QFile::exists(checkpointModel)) {
					resumeOffset  = cp.value("offset",   0).toLongLong();
					resumeChunkNo = cp.value("chunk_no", 0).toInt();
					if (resumeOffset > 0) {
						// チェックポイントの model を復元
						QFile::remove(seedDir + "/model");
						QFile::copy(checkpointModel, seedDir + "/model");
						emit logMessage(QString("♻ チェックポイントから再開: chunk %1 まで完了済み、続きから学習").arg(resumeChunkNo));
					}
				}
			}

			QFile largeFile(largePath);
			largeFile.open(QIODevice::ReadOnly);
			if (resumeOffset > 0)
				largeFile.seek(resumeOffset);

			// 前回成功サイズの 4/3 からスタート（上限 200000、exit3 で 3/4 縮小すると前回サイズに戻る）
			const int savedChunkSize = qMax(1000, ProfileManager::instance().settings().mecab.corpusChunkSize);
			int chunkSize = qMin(savedChunkSize * 4 / 3, 200000);
			emit logMessage(QString("corpus_large チャンクサイズ: %1 行（前回成功: %2 行）").arg(chunkSize).arg(savedChunkSize));
			int chunkNo = resumeChunkNo;
			bool largeFailed = false;

			// バイト単位でオフセット管理しながら行を読むヘルパー
			auto readLine = [&]() -> QString {
				QByteArray ba = largeFile.readLine();
				if (ba.endsWith('\n')) ba.chop(1);
				if (ba.endsWith('\r')) ba.chop(1);
				return QString::fromUtf8(ba);
			};
			auto atEnd = [&]() { return largeFile.pos() >= largeFileSize; };

			emit logMessage(QString("  corpus_large 開始オフセット: %1 / %2 bytes").arg(largeFile.pos()).arg(largeFileSize));
			int blockNo = resumeChunkNo;  // 読み込みブロック番号（retryとは別）
			while (!atEnd()) {
				if (m_abort) { largeFailed = true; break; }

				// チャンクを読み込む（chunkSize 行読んだ後、EOS 境界まで延ばす）
				++blockNo;
				QStringList chunkLines;
				chunkLines.reserve(chunkSize + 100);
				for (int i = 0; i < chunkSize && !atEnd(); ++i)
					chunkLines.append(readLine());
				// 末尾が EOS でなければ次の EOS まで読み進める
				while (!atEnd() && (chunkLines.isEmpty() || chunkLines.last() != "EOS"))
					chunkLines.append(readLine());
				emit logMessage(QString("  [block %1] %2 行読み込み, pos: %3/%4").arg(blockNo).arg(chunkLines.size()).arg(largeFile.pos()).arg(largeFileSize));

				// 有効なトークン行がなければスキップ
				{
					int validCount = 0;
					for (const QString& l : chunkLines)
						if (!l.isEmpty() && l != "EOS") { ++validCount; break; }
					if (validCount == 0) {
						emit logMessage(QString("  [block %1] 有効行なし、スキップ").arg(blockNo));
						continue;
					}
				}

				// exit code 3 ならチャンクサイズを 3/4 に縮小してリトライ
				int retryChunkSize = chunkSize;
				int retryStart = 0;
				bool chunkOk = false;
				while (retryChunkSize >= 100) {
					// チャンクを一時ファイルに書き出す（EOS 境界まで延ばす）
					{
						// 先頭が EOS なら読み飛ばす（前チャンクの境界調整で重複する場合）
						int startIdx = retryStart;
						while (startIdx < chunkLines.size() && chunkLines[startIdx] == "EOS")
							++startIdx;
						int endIdx = qMin(startIdx + retryChunkSize, chunkLines.size());
						// endIdx が EOS で終わっていない場合は次の EOS まで延ばす
						while (endIdx < chunkLines.size() && chunkLines[endIdx - 1] != "EOS")
							++endIdx;
						QFile tmp(chunkTmp);
						tmp.open(QIODevice::WriteOnly | QIODevice::Text);
						QTextStream out(&tmp);
						for (int i = startIdx; i < endIdx; ++i)
							out << chunkLines[i] << '\n';
					}
					++chunkNo;
					emit logMessage(QString("  chunk %1 (%2行) cost-train...").arg(chunkNo).arg(retryChunkSize));
					bool ok = runCostTrain("corpus_chunk_tmp", /*noEpsRetry=*/true);
					if (m_abort) { largeFailed = true; break; }
					if (ok) {
						// 成功したサイズをプロファイルに記録
						if (retryChunkSize < chunkSize) {
							chunkSize = retryChunkSize;
							ProfileManager::instance().settings().mecab.corpusChunkSize = chunkSize;
							ProfileManager::instance().save();
							emit logMessage(QString("  チャンクサイズを %1 行としてプロファイルに保存").arg(chunkSize));
						}
						const int prevRetryStart = retryStart;
						retryStart += retryChunkSize;
						// EOS のみ残っている場合は処理済みとみなす
						{
							int skip = retryStart;
							while (skip < chunkLines.size() && chunkLines[skip] == "EOS") ++skip;
							if (skip >= chunkLines.size()) retryStart = chunkLines.size();
						}
						// チェックポイント保存（model をコピー＋オフセット＋チャンクハッシュ記録）
						{
							QFile::remove(checkpointModel);
							QFile::copy(seedDir + "/model", checkpointModel);
							// チャンク内容の MD5 を計算
							QCryptographicHash hasher(QCryptographicHash::Md5);
							for (int i = prevRetryStart; i < prevRetryStart + retryChunkSize && i < chunkLines.size(); ++i)
								hasher.addData((chunkLines[i] + '\n').toUtf8());
							QSettings cp(checkpointIni, QSettings::IniFormat);
							cp.setValue("corpus_large_size", largeFileSize);
							cp.setValue("offset",    largeFile.pos());
							cp.setValue("chunk_no",  chunkNo);
							cp.setValue("chunk_size", retryChunkSize);
							cp.setValue("stage_signature", largeSignature);
							cp.setValue(QString("chunk_hash_%1").arg(chunkNo), QString(hasher.result().toHex()));
							cp.sync();
						}
						if (retryStart >= chunkLines.size()) { chunkOk = true; break; }
						// 残りを次のチャンクとして処理（同チャンク内分割）
					} else if (exitCode == 3) {
						retryChunkSize = retryChunkSize * 3 / 4;
						emit logMessage(QString("  exit3: チャンクサイズを %1 行に縮小してリトライ").arg(retryChunkSize));
					} else {
						largeFailed = true; break;
					}
				}
				if (m_abort || largeFailed) break;
				if (!chunkOk)
					emit logMessage("  チャンク最小サイズでも収束せず、スキップして続行");
			}
			largeFile.close();
			// 成功時のみ削除（エラー時は調査用に残す）
			if (!largeFailed && !m_abort)
				QFile::remove(chunkTmp);

			if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
			if (largeFailed && exitCode != 3) { emit buildFinished(false); return; }
			emit logMessage(QString("corpus_large チャンク学習完了 (計 %1 チャンク)").arg(chunkNo));
		}

		// corpus は corpus_large の先頭部分と同一のため、corpus_large 学習済みの場合はスキップ
		const bool corpusLargeDone = QFile::exists(seedDir + "/corpus_large");
		bool ok = true;
		if (corpusLargeDone) {
			emit logMessage("corpus_large 学習済みのため corpus のコスト学習をスキップ");
		} else {
			emit logMessage("corpus でコスト学習...");
			ok = runCostTrain("corpus");
			if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
			if (!ok) {
				if (exitCode == -1) {
					emit buildFinished(false); return;
				} else if (exitCode == 3) {
					qint64 corpusSize = QFileInfo(seedDir + "/corpus").size();
					emit logMessage(QString("コスト学習: exit3 コーパスが大きすぎます（%1 MB）、既存モデルで続行")
					                .arg(corpusSize / 1024 / 1024));
				} else if (exitCode != 0) {
					emit logMessage(QString("コスト学習: exitCode=%1（既存モデルで続行）").arg(exitCode));
				}
			}
		}
			if (!QFile::exists(workModel) || !saveStageModel(largeModel)) {
				emit buildFinished(false); return;
			}
			stageState.setValue("corpus/signature", largeSignature);
			stageState.sync();
			emit logMessage("✅ corpus段階モデル保存: model_corpus_large");
		} else if (!restoreStageModel(largeModel)) {
			emit buildFinished(false); return;
		} else {
			emit logMessage("⏭ corpus段階は未変更のためスキップ");
		}

		if (rebuildMy) {
			if (!restoreStageModel(largeModel)) { emit buildFinished(false); return; }
			for (const QFileInfo& fi : myCorpusFiles) {
				emit logMessage(QString("mycorpus でコスト学習: %1").arg(fi.fileName()));
				const bool ok = runCostTrain(fi.fileName());
				if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
				if (!ok) { emit buildFinished(false); return; }
			}
			if (!saveStageModel(myModel)) { emit buildFinished(false); return; }
			stageState.setValue("mycorpus/signature", stageSignature(myInputs));
			stageState.sync();
			emit logMessage("✅ mycorpus段階モデル保存: model_mycorpus");
		} else {
			emit logMessage("⏭ mycorpus段階は未変更のためスキップ");
		}

		if (rebuildAuto) {
			if (!restoreStageModel(myModel)) { emit buildFinished(false); return; }
			for (const QFileInfo& fi : autoCorpusFiles) {
				emit logMessage(QString("autocorpus でコスト学習: %1").arg(fi.fileName()));
				const bool ok = runCostTrain(fi.fileName());
				if (m_abort) { emit logMessage("ビルドを中断しました"); emit buildFinished(false); return; }
				if (!ok) { emit buildFinished(false); return; }
			}
			if (!saveStageModel(autoModel)) { emit buildFinished(false); return; }
			stageState.setValue("autocorpus/signature", stageSignature(autoInputs));
			stageState.sync();
			emit logMessage("✅ autocorpus段階モデル保存: model_autocorpus");
		} else {
			emit logMessage("⏭ autocorpus段階は未変更のためスキップ");
		}
		}
	}
    drainLog();

	if (fullBuild_ || isRebuildRequired({ seedDir+"/*.csv", autoModel }, { outDir+"/Noun.csv", outDir+"/left-id.def" }, &localLog)) {
        drainLog();
		emit logMessage("=== 辞書生成の開始 ===");
		// 最終段階の固定モデルを使用する。初回失敗時のみ元IPADICへフォールバックする。
		const bool useAutoModel = QFile::exists(autoModel)
			&& (hasBaseCorpus || hasLocalOnlyCorpus);
		QString dictGenModel = useAutoModel
			? "model_autocorpus"
			: "mecab-ipadic-2.7.0-20070801U8.model";
		execProcessQt(dictGenExe,
					  { "-o", outDir, "-m", dictGenModel },
					  seedDir,
					  &exitCode, nullptr, buildLog, &m_abort);
		if (m_abort) { emit logMessage("⛔ ビルドを中断しました"); emit buildFinished(false); return; }
		if (exitCode != 0) {
			emit logMessage("❌ 辞書生成に失敗しました");
			emit buildFinished(false);
			return;
		}
		// 新しい matrix.def が生成されたので .orig を削除（次回補正で再バックアップ）
		QFile::remove(outDir + "/matrix.def.orig");
		// 新しい辞書CSVが生成されたので、単語コスト補正の基準バックアップも更新する。
		for (const QFileInfo& fi : QDir(outDir).entryInfoList({ "*.wordcost.orig" }, QDir::Files))
			QFile::remove(fi.absoluteFilePath());
	}
    drainLog();

	emit logMessage("🔧 表層限定の単語コスト補正中...");
	if (!applyWordCostAdjustments(seedDir, outDir, &logQueue)) {
        drainLog();
		emit logMessage("❌ 単語コスト補正に失敗しました");
		emit buildFinished(false);
		return;
	}
    drainLog();

	// matrix.def コスト補正（seed/matrix_adjust.def が存在する場合）
	emit logMessage("🔧 matrix.def コスト補正中...");
	if (!applyMatrixAdjustments(seedDir, outDir, &logQueue)) {
        drainLog();
		emit logMessage("❌ matrix.def 補正に失敗しました");
		emit buildFinished(false);
		return;
	}
    drainLog();

	// 最終インデックス: seed ファイルまたは matrix_adjust.def が更新されていれば再実行
	const bool matrixAdjustNewer = QFile::exists(seedDir + "/matrix_adjust.def") &&
	    isRebuildRequired({ seedDir + "/matrix_adjust.def" }, { outDir + "/matrix.bin" }, nullptr);
	const bool wordAdjustNewer = QFile::exists(seedDir + "/word_cost_adjust.def") &&
	    isRebuildRequired({ seedDir + "/word_cost_adjust.def" }, { outDir + "/sys.dic" }, nullptr);
	// char.def / unk.def の変更でも最終インデックスを再実行する（CSV 未変更でも反映させるため）
	const bool charDefNewer = isRebuildRequired({ outDir + "/char.def", outDir + "/unk.def" },
	                                             { outDir + "/char.bin" }, nullptr);
	if (matrixAdjustNewer || wordAdjustNewer || charDefNewer || isRebuildRequired({ seedDir+"/*.csv", seedDir+"/matrix.def", seedDir+"/model" }, { outDir+"/sys.dic", outDir+"/matrix.bin", outDir+"/char.bin" }, &localLog)) {
        drainLog();
		emit logMessage("=== 最終インデックス更新 ===");

		// 旧 naist-jdic.csv を outDir から削除する（naist-jdic_modified.csv に置き換わっているため）
		// dict-gen が以前の seed から出力した naist-jdic.csv が残っていると、
		// naist-jdic_modified.csv の修正が無効化される重複エントリ（冒=動詞・冒る/オカセ 等）が
		// 再び dict-index に取り込まれてしまう。
		for (const QString& legacyName : { "naist-jdic.csv", "_naist-jdic.csv" }) {
			const QString legacyPath = outDir + "/" + legacyName;
			if (QFile::exists(legacyPath) && QFile::exists(outDir + "/naist-jdic_modified.csv")) {
				if (QFile::remove(legacyPath))
					emit logMessage("🗑 旧ファイル削除: " + legacyName + " (naist-jdic_modified.csv を優先)");
				else
					emit logMessage("⚠ 削除失敗: " + legacyName);
			}
		}

		// seed の char.def / unk.def を final へ同期（seed の変更が最終ビルドに反映されるよう）
		for (const QString& f : { "char.def", "unk.def" }) {
			const QString src = seedDir + "/" + f;
			const QString dst = outDir  + "/" + f;
			if (QFile::exists(src)) {
				QFile::remove(dst);
				if (!QFile::copy(src, dst))
					emit logMessage("⚠ コピー失敗: " + f);
			}
		}
		execProcessQt(dictIndexExe,
					  { "-f", "utf-8", "-t", "utf-8" },
					  outDir,
					  &exitCode, nullptr, buildLog, &m_abort);
		if (m_abort) { emit logMessage("⛔ ビルドを中断しました"); emit buildFinished(false); return; }

		if (exitCode != 0) {
			emit logMessage(QString("最終インデックス更新に失敗: exitCode = %1").arg(exitCode));
			emit logMessage("voicevox-core ver0.16 で辞書ファイルのロックが解除される予定です。");
			emit logMessage("再起動後にリトライを行います。");

			auto& settings = ProfileManager::instance().settings();
			settings.oper.needDictIndexRetry = true;
			ProfileManager::instance().save();
			emit buildFinished(false);
			return;
		}
	}
    drainLog();

	emit logMessage("✅ MeCab 辞書ビルドが完了しました。");
	// 辞書ビルド全体成功 → 作業モデルとチェックポイントをクリア。
	// 固定名の3段階モデルは次回の差分学習に使うため残す。
	QFile::remove(workModel);
	QFile::remove(seedDir + "/corpus_large_checkpoint.ini");
	QFile::remove(seedDir + "/model_checkpoint");
    emit buildFinished(true);
}

#if 0
bool BuildSysDicThread::runCommand(const QString& cmd, const QStringList& args) {
    QProcess proc;
    proc.setProgram(cmd);
    proc.setArguments(args);
    proc.setProcessChannelMode(QProcess::MergedChannels);

    emit logMessage("▶️ 実行: " + cmd + " " + args.join(" "));
    proc.start();

    if (!proc.waitForStarted()) {
        emit logMessage("❌ コマンド開始失敗: " + cmd);
        return false;
    }

    while (proc.state() == QProcess::Running || proc.bytesAvailable()) {
        proc.waitForReadyRead(100);
        QByteArray output = proc.readAllStandardOutput();
        if (!output.isEmpty())
            emit logMessage(QString::fromLocal8Bit(output));
    }

    proc.waitForFinished();
    int exitCode = proc.exitCode();

    if (exitCode != 0) {
        emit logMessage("❌ 終了コード " + QString::number(exitCode));
        return false;
    }

    return true;
}
#endif

#include <QStringDecoder>

// outputAll（プロセスの全出力）から "adding virtual node: <feature>" を抽出する。
// mecab-cost-train は進捗表示（"9100... 9200..." 等）と改行なしで混在させて出力することがあるため、
// 単純な改行split では拾えない。"virtual node:" の直後から、次の "virtual node:" 出現・進捗数字列
// （\d+\.\.\.）・文字列末尾のいずれかまでを1件として切り出す。
static QStringList extractVirtualNodeFeatures(const QString& text)
{
	static const QRegularExpression re(
		u"virtual\\s*node:\\s*((?:(?!virtual\\s*node:)(?!\\d+\\.\\.\\.).)*)"_qs);
	QStringList result;
	auto it = re.globalMatch(text);
	while (it.hasNext()) {
		const QRegularExpressionMatch m = it.next();
		const QString feature = m.captured(1).trimmed();
		if (!feature.isEmpty())
			result << feature;
	}
	return result;
}

bool execProcessQt(const QString& processPath,
                   const QStringList& arguments,
                   const QString& execFolder,
                   int* exitCode,
                   QString* output,
                   std::function<void(const QString&)> logFn,
                   const std::atomic<bool>* abortFlag)
{
    // ログ出力ヘルパー: logFn が指定されていれば使用、なければグローバル logQueue へ
    auto log = [&](const QString& m) {
        if (logFn) logFn(m);
        else logQueue.push(m);
    };

    QProcess process;
	QByteArray acc;
//    messageBuff msgBuff;
	QString outputAll;     // 受けバッファ最終パース用 全文
	QString pendingChunk;  // 受けバッファUIに流すための未確定末尾

	QStringDecoder decoder(QStringDecoder::Utf8);
	auto decode = [&](const QByteArray& bytes){ return decoder(bytes); };
// フラッシュ（未処理の端数を文字に）
	auto flushDecoder = [&]() {	return decoder(QByteArrayView()); };	// 空を渡すと残りを吐く

	// "virtual node" 関連の断片（分断されて "ding virtual node:" 等になったり、進捗数字
	// "9100... 9200..." が挟まったりする）はライブ表示からは丸ごと除外する。
	// 正確な集計は後で outputAll 全体に正規表現をかけて行う（下記 extractVirtualNodeFeatures）。
	auto captureAndFilter = [&](const QString& s) -> QString {
		int idx = s.indexOf(u"node:"_qs);
		if (idx < 0) return s;
		return s.left(idx);  // 表示には "node:" より前の部分だけ残す
	};

	// チャンクをUIに吐く関数（\n と \r を区切りとして扱う）
	auto flushToUI = [&](bool force=false){
		// \n または \r を区切りとして最後の区切り位置まで吐く
		int cut = -1;
		for (int i = pendingChunk.size() - 1; i >= 0; --i) {
			if (pendingChunk[i] == u'\n' || pendingChunk[i] == u'\r') {
				cut = i;
				break;
			}
		}
		if (cut >= 0) {
			QString toEmit = pendingChunk.left(cut + 1);
			// \r と \n で分割し、\r 区切りの行には "\r" プレフィックスを付けて push
			int pos = 0;
			while (pos <= cut) {
				// 次の区切り文字を探す
				int next = pos;
				while (next <= cut && toEmit[next] != u'\n' && toEmit[next] != u'\r') ++next;
				if (next > pos) {
					QString ln = toEmit.mid(pos, next - pos);
					ln = captureAndFilter(ln);
					bool isCr = (next <= cut && toEmit[next] == u'\r');
					if (!ln.isEmpty())
						log(isCr ? u"\r"_qs + ln : ln);
				}
				// \r\n をまとめてスキップ
				if (next <= cut && toEmit[next] == u'\r' && next + 1 <= cut && toEmit[next + 1] == u'\n')
					pos = next + 2;
				else
					pos = next + 1;
			}
			pendingChunk.remove(0, cut + 1);
		}
		// サイレンス回避：大きくなり過ぎたら強制吐き
		if (force || pendingChunk.size() > 2048) {
			if (!pendingChunk.isEmpty()) {
				QString filtered = captureAndFilter(pendingChunk);
				if (!filtered.isEmpty())
					log(filtered);
				pendingChunk.clear();
			}
		}
	};

	QObject::connect(&process, &QProcess::readyRead, [&](){
		QByteArray chunk = process.readAll();          // 改行待たず全部吸う
		QString text = decode(chunk);                  // 境界安全なインクリメンタル変換
		outputAll += text;                             // 最終解析用に蓄積
		pendingChunk += text;                          // UI向けバッファ
		flushToUI(false);                              // 改行があれば吐く。なければ貯める
	});

    // 初期メッセージ出力（コマンドライン形式）
	log(QString("▶ %1 %2").arg(QFileInfo(processPath).fileName(), arguments.join(" ")));

//	logQueue.push(QString("ビルド開始しました"));
    process.setWorkingDirectory(execFolder);
    process.setProgram(processPath);
    process.setArguments(arguments);
    process.setProcessChannelMode(QProcess::MergedChannels);  // 標準出力＋エラー出力

//	QObject::connect(&process, &QProcess::readyRead, [&](){
//		acc += process.readAll();                 // ← 改行待たず全部
//	});
/*
	QObject::connect(&process, &QProcess::readyReadStandardOutput, [&]() {
        while (process.canReadLine()) {
            QByteArray line = process.readLine();
			logQueue.push(QString::fromUtf8(line).trimmed());
			qDebug() << "標準出力:" << QString::fromUtf8(line).trimmed();
        }
    });
*/
    process.start();

    if (!process.waitForStarted(5000)) {
		log("プロセスの起動に失敗しました。");
        return false;
    }

    while (process.state() == QProcess::Running) {
        process.waitForFinished(100);			// チャンクで待機
        // ※ QCoreApplication::processEvents() はメインスレッド専用のため呼ばない
        if (abortFlag && abortFlag->load()) {
            log("⛔ 中断要求により強制終了します");
            process.kill();
            process.waitForFinished(3000);
            if (exitCode) *exitCode = -1;
            return false;
        }
    }

//	process.waitForFinished();	// 終了まで待つ
	process.waitForFinished(-1);

// デコーダの残りを反映
	QString tail = flushDecoder();
	if (!tail.isEmpty()) {
		outputAll += tail;
		pendingChunk += tail;
	}
// 残りもUIへ
	flushToUI(true);

// 以降、outputAll を "\r\n"→"\n" 正規化してパース
	outputAll.replace(u"\r\n"_qs, u"\n"_qs);

	// ライブ表示から除外していた "virtual node" をまとめてエラーとして表示（重複除去済み）
	{
		const QStringList features = extractVirtualNodeFeatures(outputAll);
		if (!features.isEmpty()) {
			QSet<QString> seen;
			QStringList unique;
			for (const QString& f : features) {
				if (seen.contains(f)) continue;
				seen.insert(f);
				unique << f;
			}
			log(QString("❌ バーチャルノード検出 (%1件、重複除去済み):").arg(unique.size()));
			for (const QString& f : unique)
				log(u"  adding virtual node: "_qs + f);
		}
	}

/*
	acc += process.readAll();
    // 残り出力（プロセス終了後）
//    QByteArray remaining = process.readAllStandardOutput();
    QByteArray remaining = acc;
    if (!remaining.isEmpty()) {
        QList<QByteArray> lines = remaining.split('\n');
        for (const auto& line : lines) {
            if (!line.trimmed().isEmpty())
				logQueue.push(QString::fromUtf8(line).trimmed());
        }
    }
*/
    if (exitCode) {
        *exitCode = process.exitCode();
    }

    if (process.exitStatus() == QProcess::CrashExit) {
		log("プロセスがクラッシュしました。");
        return false;
    }
    if (output) {
//        *output = remaining.trimmed();	// 不要な末尾改行を削除
        *output = outputAll;				// 不要な末尾改行を削除
   }

    return true;
}
