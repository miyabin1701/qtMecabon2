#include "buildsysdic.h"
#include "profilemanager.h"
#include "messagebuff.h"
#include "soundplaystate.h"
#include "mecabif.h"
#include "playlinevvoxcore.h"
#include <QDebug>
#include <QString>
#include <QFileInfo>
#include <QDir>
#include <QStringList>
#include <QProcess>
//#include <QTextCodec>
#include "messageBuff.h"

extern profileValues* pprof;

#ifdef Q_OS_WIN

#include <Windows.h>
#include <io.h>
#include <fstream>
#include <QMessageBox>

// ===== Windows専用実装 =====
buildSysDic::buildSysDic(QObject *parent) : QThread{parent} {}

bool buildSysDic::isMakeCompere(QString farstPath, QString targetPath)
{
    if (farstPath.contains(',')) {
        const QStringList parts = farstPath.split(',', Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            if (isMakeCompere(part.trimmed(), targetPath)) return true;
        }
        return false;
    }

    if (farstPath.contains('*')) {
        QFileInfo targetInfo(targetPath);
        QDir targetDir(targetInfo.absoluteDir());

        const QFileInfoList farstFiles = QDir().entryInfoList({ farstPath }, QDir::Files);
        for (const QFileInfo &farstFile : farstFiles) {
            QFileInfo matchTarget(targetDir.filePath(farstFile.fileName()));
            if (matchTarget.exists()) {
                if (farstFile.lastModified() < matchTarget.lastModified())
                    return true;
            }
        }
        return false;
    } else {
        if (targetPath.contains(',')) {
            const QStringList parts = targetPath.split(',', Qt::SkipEmptyParts);
            for (const QString &part : parts) {
                if (isMakeCompere(farstPath, part.trimmed())) return true;
            }
            return false;
        }

        if (targetPath.contains('*')) {
            QFileInfo farstInfo(farstPath);
            if (!farstInfo.exists()) return false;

            QFileInfo targetInfo(targetPath);
            QDir targetDir(targetInfo.absoluteDir());
            const QFileInfoList targetFiles = QDir().entryInfoList({ targetPath }, QDir::Files);

            for (const QFileInfo &targetFile : targetFiles) {
                if (farstInfo.lastModified() < targetFile.lastModified())
                    return true;
            }
            return false;
        } else {
            QFileInfo farstInfo(farstPath);
            QFileInfo targetInfo(targetPath);
            if (!farstInfo.exists() || !targetInfo.exists()) return false;
            return farstInfo.lastModified() < targetInfo.lastModified();
        }
    }
}

QString exchgFileName(QString path, QString fileName)
{
    QFileInfo info(path);
    QDir dir = info.dir();
    return dir.filePath(fileName);
}

// ワーカースレッドからGUIメソッドをスレッドセーフに呼び出すヘルパー
static void postAppendText(InfoWindow* info, const QString& text)
{
    QMetaObject::invokeMethod(info, [info, text]() { info->appendText(text); }, Qt::QueuedConnection);
}

static void postUpdateLastLine(InfoWindow* info, const QString& text)
{
    QMetaObject::invokeMethod(info, [info, text]() { info->updateLastLine(text); }, Qt::QueuedConnection);
}

DWORD execProcessQt(const QString& processPath, const QString& processOption, const QString& execFolder, DWORD* pdwExitCode)
{
    InfoWindow* info = InfoWindow::instance();  // Singleton または外部注入方式に合わせてください
    postAppendText(info, "実行フォルダ: " + execFolder);
    postAppendText(info, "コマンド: " + processPath + " " + processOption);

    QProcess process;
    process.setWorkingDirectory(execFolder);
    process.setProgram(processPath);
    process.setArguments(QProcess::splitCommand(processOption));
    process.setProcessChannelMode(QProcess::MergedChannels);

    process.start();

    if (!process.waitForStarted()) {
        postAppendText(info, QString("プロセス開始失敗: %1").arg(process.errorString()));
        return HRESULT_FROM_WIN32(1);
    }

    QString currentLine;
    QByteArray buffer;

    while (process.state() != QProcess::NotRunning || process.bytesAvailable()) {
        if (!process.waitForReadyRead(100))
            continue;

        buffer += process.readAll();

        for (int i = 0; i < buffer.size(); ++i) {
            char ch = buffer[i];

            if (ch == '\r') {
                if (i + 1 < buffer.size() && buffer[i + 1] == '\n') {
                    postAppendText(info, currentLine);
                    currentLine.clear();
                    ++i;  // skip \n
                } else {
                    postUpdateLastLine(info, currentLine);
                    currentLine.clear();
                }
            } else if (ch == '\n') {
                postAppendText(info, currentLine);
                currentLine.clear();
            } else {
                currentLine.append(ch);
            }
        }

        buffer.clear();
    }

    if (!currentLine.isEmpty()) {
        postAppendText(info, currentLine);
    }

    process.waitForFinished();

    if (pdwExitCode)
        *pdwExitCode = process.exitCode();

    return S_OK;
}

void buildSysDic::append(wchar_t* pwszused, wchar_t* pwszcorpus)
{
    // ...（既存の実装をそのまま配置）
}

bool renameModel(const QString& folderPath, QString& newModelPath)
{
    QDir dir(folderPath);
    QFileInfo modelFile(dir.filePath("model"));

    if (!modelFile.exists()) {
        return false;
    }

    QDateTime lastModified = modelFile.lastModified();
    QString timestamp = lastModified.toString("-yyyyMMddhhmmss");

    QString oldPath = modelFile.absoluteFilePath();
    newModelPath = oldPath + timestamp;

    qDebug() << QString("qsModel    [%1]").arg(oldPath);
    qDebug() << QString("qsNewmodel [%1]").arg(newModelPath);

    return QFile::rename(oldPath, newModelPath);
}

void buildSysDic::run()
{
    QString workDir = "./dicdir";
    DWORD exitCode = 0;

    InfoWindow* info = InfoWindow::instance();  // Singleton または外部から渡す方式に応じて変更

    info->appendText("=== 初期辞書インデックス生成 ===");
    execProcessQt("mecab-dict-index.exe", "-d . -o ./out", workDir, &exitCode);

    info->appendText("=== コスト学習の開始 ===");
    execProcessQt("mecab-cost-train.exe", "-o model -f utf-8 -t utf-8 corpus.txt", workDir, &exitCode);

    QString renamed;
    if (renameModel(workDir, renamed)) {
        info->appendText("モデルをリネームしました: " + renamed);
    } else {
        info->appendText("モデルのリネームに失敗しました");
    }

    info->appendText("=== 辞書生成の開始 ===");
    execProcessQt("mecab-dict-gen.exe", "-o ./out", workDir, &exitCode);

    info->appendText("=== 最終インデックス更新 ===");
    execProcessQt("mecab-dict-index.exe", "-d . -o ./out", workDir + "/out", &exitCode);

    if (exitCode != 0) {
        info->appendText(QString("mecab-dict-index.exe 失敗: exitCode = %1").arg(exitCode));
        info->appendText("voicevox-core ver0.16で辞書ファイルのロックが外れて辞書ビルドが成功する予定です！");
        info->appendText("再起動時に、再度このステップをリトライします。再起動してください！");
		settings.oper.needDictIndexRetry = true;
		ProfileManager::instance().save();
    }

    info->appendText("=== 辞書ビルド処理終了 ===");
}

buildSysDic::runDictIndexFinal()
{	QString workDir = "./dicdir";
    DWORD exitCode = 0;

    InfoWindow* info = InfoWindow::instance();  // Singleton または外部から渡す方式に応じて変更
	info->appendText("=== 最終インデックス更新 ===");
    execProcessQt("mecab-dict-index.exe", "-d . -o ./out", workDir + "/out", &exitCode);

    if (exitCode != 0) {
        info->appendText(QString("mecab-dict-index.exe 失敗: exitCode = %1").arg(exitCode));
	}

}

#else  // ===== 非Windows環境 =====

buildSysDic::buildSysDic(QObject *parent) : QThread{parent} {}

void buildSysDic::run()
{
    qDebug() << "[buildSysDic] 非Windows環境では辞書ビルドは未実装です。";
    // ここで将来QProcess版を追加予定
}

buildSysDic::runDictIndexFinal()
{
    qDebug() << "[buildSysDic] 非Windows環境では辞書ビルドは未実装です。";
}

#endif // Q_OS_WIN
