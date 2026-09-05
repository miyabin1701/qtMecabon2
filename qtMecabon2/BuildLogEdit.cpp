#include "BuildLogEdit.h"
#include "Globals.h"
#include "profilemanager.h"
#include <QScrollBar>
#include <QMenu>
#include <QFile>
#include <QRegularExpression>
#include <QHash>

namespace {
// InfoWindow.cpp の同名ヘルパーと同じ理由（Qt標準メニュー項目が翻訳ファイル未導入で
// 英語のまま出て、自前追加の日本語項目と混在してしまうため）。
void localizeStandardContextMenu(QMenu* menu)
{
    static const QHash<QString, QString> kJaLabels = {
        { QStringLiteral("undo"),       BuildLogEdit::tr("元に戻す") },
        { QStringLiteral("redo"),       BuildLogEdit::tr("やり直し") },
        { QStringLiteral("cut"),        BuildLogEdit::tr("切り取り") },
        { QStringLiteral("copy"),       BuildLogEdit::tr("コピー") },
        { QStringLiteral("paste"),      BuildLogEdit::tr("貼り付け") },
        { QStringLiteral("delete"),     BuildLogEdit::tr("削除") },
        { QStringLiteral("select all"), BuildLogEdit::tr("すべて選択") },
    };
    for (QAction* act : menu->actions()) {
        if (act->isSeparator() || act->menu()) continue;
        // createStandardContextMenu() の項目は "&Copy\tCtrl+C" のようにタブ区切りで
        // ショートカット文字列が付加されている。タブより前だけを判定キーにする
        // （そのままだと "copy\tctrl+c" になり一致しなかったバグの修正）。
        QString text = act->text();
        const int tabIdx = text.indexOf(QLatin1Char('\t'));
        const QString shortcutSuffix = tabIdx >= 0 ? text.mid(tabIdx) : QString();
        QString key = tabIdx >= 0 ? text.left(tabIdx) : text;
        key.remove('&');
        key = key.trimmed().toLower();
        const auto it = kJaLabels.find(key);
        if (it != kJaLabels.end()) act->setText(it.value() + shortcutSuffix);
    }
}

// TextCanvas.cpp / InfoWindow.cpp の同名ヘルパーと同じ理由（背景色未指定だとOS既定のまま
// になり、「テキスト背景色 黒」設定と無関係な見た目になってしまうため）。
QString popupMenuStyleSheet(bool dark)
{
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
} // namespace

BuildLogEdit::BuildLogEdit(QWidget* parent)
    : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setWordWrapMode(QTextOption::NoWrap);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setFrameStyle(QFrame::NoFrame);
    setStyleSheet("background-color: #222; color: #DDD; font-family: Consolas, Monospace;");
}

void BuildLogEdit::appendLine(const QString& line)
{
    this->appendPlainText(line);
    QScrollBar* bar = this->verticalScrollBar();
    bar->setValue(bar->maximum());
}

void BuildLogEdit::contextMenuEvent(QContextMenuEvent* event)
{
    QMenu* menu = createStandardContextMenu();  // 標準メニュー取得
    localizeStandardContextMenu(menu);  // 標準項目のラベルを日本語に統一
    menu->setStyleSheet(popupMenuStyleSheet(ProfileManager::instance().settings().other.selBackColorBlack));

    menu->addSeparator();

    QAction* buildAction = new QAction(tr("辞書ビルド"), this);
    buildAction->setEnabled(!building_);
    connect(buildAction, &QAction::triggered, this, [this]() {
        emit requestBuildDictionary();
    });
    menu->addAction(buildAction);

    QAction* abortAction = new QAction(tr("ビルド中止"), this);
    abortAction->setEnabled(building_);
    connect(abortAction, &QAction::triggered, this, [this]() {
        emit requestAbortBuild();
    });
    menu->addAction(abortAction);

    QAction* infoLogAction = new QAction(tr("情報ログ"), this);
    connect(infoLogAction, &QAction::triggered, this, [this]() {
        emit requestShowInfoLog();
    });
    menu->addAction(infoLogAction);

    // タグジャンプ: 現在行の [N] と上方向のファイルパスを解析
    QTextCursor cursor = textCursor();
    int currentLine = cursor.blockNumber();
    QStringList lines = toPlainText().split('\n');
    QString tagJumpFile;
    int tagJumpLine = -1;
    if (currentLine >= 0 && currentLine < lines.size()) {
        QRegularExpression lineNumRe(R"(^\s*\[(\d+)\])");
        QRegularExpressionMatch m = lineNumRe.match(lines[currentLine]);
        if (m.hasMatch()) {
            tagJumpLine = m.captured(1).toInt();
            for (int i = currentLine - 1; i >= 0; --i) {
                QString candidate = lines[i].trimmed();
                if (!candidate.isEmpty() && QFile::exists(candidate)) {
                    tagJumpFile = candidate;
                    break;
                }
            }
        }
    }
    QAction* tagJumpAction = new QAction(tr("タグジャンプ"), this);
    tagJumpAction->setEnabled(!tagJumpFile.isEmpty() && tagJumpLine > 0);
    connect(tagJumpAction, &QAction::triggered, this, [this, tagJumpFile, tagJumpLine]() {
        emit requestTagJump(tagJumpFile, tagJumpLine);
    });
    menu->addSeparator();
    menu->addAction(tagJumpAction);

    execMenuSafely(menu, event->globalPos());
    delete menu;
}
