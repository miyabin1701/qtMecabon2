#include "mainwindow.h"
#include "profilemanager.h"
#include "winpretranslatemessage.h"
#include "Globals.h"
#include "SharedCorrectionDb.h"

#include <QApplication>
#include <QScreen>
#include <QLocale>
#include <QTranslator>
#include <QMessageBox>
#include <QPushButton>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("qtMecabon2"));
    QCoreApplication::setApplicationVersion(APP_VERSION);

    // GUIと同じ共有DB生成・監査処理を自動検証や保守作業からも利用できる入口。
    // --export-shared-db <source.sqlite> <output.sqlite>
    // --audit-shared-db <shared.sqlite>
    const QStringList arguments = QCoreApplication::arguments();
    const int exportArg = arguments.indexOf(QStringLiteral("--export-shared-db"));
    if (exportArg >= 0 && exportArg + 2 < arguments.size()) {
        SharedCorrectionDbResult result;
        const bool ok = SharedCorrectionDb::exportDistributable(
            arguments[exportArg + 1], arguments[exportArg + 2], &result);
        QTextStream stream(ok ? stdout : stderr);
        stream << (ok ? "OK" : "ERROR") << " readings=" << result.readingCount
               << " links=" << result.linkCount << " statistics=" << result.statisticsCount;
        if (!result.error.isEmpty()) stream << " message=" << result.error;
        stream << Qt::endl;
        return ok ? 0 : 1;
    }
    const int auditArg = arguments.indexOf(QStringLiteral("--audit-shared-db"));
    if (auditArg >= 0 && auditArg + 1 < arguments.size()) {
        SharedCorrectionDbResult result;
        const bool ok = SharedCorrectionDb::auditDistributable(arguments[auditArg + 1], &result);
        QTextStream stream(ok ? stdout : stderr);
        stream << (ok ? "OK" : "ERROR") << " readings=" << result.readingCount
               << " links=" << result.linkCount << " statistics=" << result.statisticsCount;
        if (!result.error.isEmpty()) stream << " message=" << result.error;
        stream << Qt::endl;
        return ok ? 0 : 1;
    }
    // ✅ プロファイルを先に読み込み（表示設定など含む）
    ProfileManager::instance().load();

    MainWindow w;
    {   // 初期ウィンドウサイズ: 全角22文字分の幅・画面高さに合わせる
        const auto& settings = ProfileManager::instance().settings();
        QFont editorFont;
        editorFont.setPointSize(settings.oper.editorFontSize);
        QFontMetrics fm(editorFont);
        int charWidth = fm.horizontalAdvance(QChar(0x3042));  // 'あ' で全角幅を計測
        int initWidth = charWidth * 22 + 60;  // 22文字 + スクロールバー・マージン

        QScreen* screen = QApplication::primaryScreen();
        int screenH = screen ? screen->availableGeometry().height() : 800;
        w.resize(initWidth, screenH - 40);
    }
    w.setMinimumSize(0, 0);  // ← 明示的に最小サイズをゼロに解放//    QTimer::singleShot(0, this, &WindowedTextEditor::positionZoomButtons);

    // ✅ 表示前に設定反映（位置・サイズなど）
    const auto& winGeom = ProfileManager::instance().settings().other;
    if (!winGeom.editorPath.isEmpty()) {
        // （例）将来のための座標保存などに応じて使う
    }
	HWND hwnd = (HWND)(w.winId());  // ← ここで HWND を生成

    // ✅ MainWindow構築済み → 安全に渡せる
    winPreTranslateMessage* filter = new winPreTranslateMessage(app, hwnd);

    // シグナル接続
    QObject::connect(filter, &winPreTranslateMessage::sigConsoleDisplayState,
                     &w, &MainWindow::onConsoleDisplayState);

    QObject::connect(filter, &winPreTranslateMessage::sigAboutbox,
                     &w, &MainWindow::onAboutboxRequested);

    w.show();

    // 設定パスの存在チェック（不明なパスをユーザーに通知）
    {
        QStringList errors = ProfileManager::checkPathSettings();
        if (!errors.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, "設定パスが見つかりません",
                "以下のファイル/フォルダが見つかりません。\n"
                "設定画面で確認してください。\n\n" + errors.join("\n\n"),
                QMessageBox::Ok, nullptr);
            QPushButton* openSettingsBtn = box.addButton("設定を開く", QMessageBox::ActionRole);
            box.exec();
            if (box.clickedButton() == openSettingsBtn) {
                w.openSettingsDialog();
            }
        }
    }

     // ✅ 終了時に設定保存
//    QObject::connect(&app , &QCoreApplication::aboutToQuit, [] {
//        ProfileManager::instance().save();
//    });
    return app .exec();
}
