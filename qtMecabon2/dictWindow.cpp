#include "DictWindow.h"
#include "profilemanager.h"
#include <QVBoxLayout>
#include <QDir>
#include <QList>
#include <QDirIterator>
#include <QString>
#include <QFile>
#include <QTextStream>

DictWindow::DictWindow(QWidget* parent)
    : QWidget(parent)
{
    setWindowTitle(tr("辞書メッセージ"));

    // タスクバーにも表示されるようにする
    setWindowFlags(Qt::Window);  // Qt::Tool ではなく Qt::Window にする
    resize(400, 200);

    logEdit_ = new QPlainTextEdit(this);
    logEdit_->setReadOnly(true);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(logEdit_);
    setLayout(layout);
}

void DictWindow::showEntryFor(const QString& word)
{
    // ダミー実装（本来は辞書を検索）
    logEdit_->appendPlainText(tr("【検索語】%1").arg(word));
    logEdit_->appendPlainText(tr("→ 該当エントリが見つかりました（仮）"));
}

void DictWindow::onSearchCsvForSelectedWord(const QString& word)
{   const SettingValues& settings = ProfileManager::instance().settings();

    QString seedDir = settings.mecab.systemDictionaryBuildFolder + "/seed";
    if (!QDir(seedDir).exists()) {
		logEdit_->appendPlainText(tr("seedフォルダーが見つかりません。"));
        return;
    }

    QList<QString> results;
    QDirIterator it(seedDir, QStringList() << "*.csv", QDir::Files);
    while (it.hasNext()) {
        QString filePath = it.next();
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;

        QTextStream in(&file);
        int lineNumber = 0;
        QStringList matches;
        while (!in.atEnd()) {
            QString line = in.readLine();
            ++lineNumber;
            if (line.startsWith(word + ",")) {
                matches << QString("  %1: %2").arg(lineNumber).arg(line);
            }
        }

        if (!matches.isEmpty()) {
            results << QString("【%1】").arg(QFileInfo(filePath).fileName());
            results << matches;
        }
    }

    if (results.isEmpty()) {
		logEdit_->appendPlainText(tr("一致する語彙は見つかりませんでした。"));
    } else {
		logEdit_->appendPlainText(results.join("\n"));
    }
}

