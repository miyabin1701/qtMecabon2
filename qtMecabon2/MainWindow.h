#ifndef MAINWINDOW_H
#define MAINWINDOW_H

    // MainWindow.h
#pragma once
#include <QMainWindow>
#include <QMessageBox>
#include <QSplitter>
#include <QHBoxLayout>
#include <QToolButton>
#include <QFutureWatcher>
//#include "WindowedTextEditor.h"
//#include "WindowedTextViewer.h"
//#include "RightPanelWidget.h"

class WindowedTextEditor;
class InfoWindow;

QT_BEGIN_NAMESPACE
    namespace Ui { class MainWindow; }
QT_END_NAMESPACE

        class MainWindow : public QMainWindow {
        Q_OBJECT

    public:
        explicit MainWindow(QWidget* parent = nullptr);
        void closeEvent(QCloseEvent* event);
        void loadSettings();
        void saveSettings();

//private slots:
//    void toggleRightPanel();
//    void toggleLeftPanel();
public slots:
    void onConsoleDisplayState();
    void onAboutboxRequested();

public:
    InfoWindow* getInfoWindow() const { return infoWindow; }
    WindowedTextEditor* getEditor() const { return editor; }
    QString getSelectedText() const;
    void refreshTeikeibun();
    void openSettingsDialog();

protected:
    void resizeEvent(QResizeEvent* event) override;
	void showEvent(QShowEvent* event) override;

// メンバー変数
    public:
		bool waitingForClose = false;
		bool userCancelledWaiting = false;
		QMessageBox* waitingBox = nullptr;
		bool fetchWaitPollActive = false;  // Web小説取得完了待ちのポーリングタイマーが起動中か
		bool runFlagsWaitPollActive = false;  // 終了時runFlags==0待ちのポーリングタイマーが起動中か

    private:
        WindowedTextEditor* editor;

		InfoWindow* infoWindow = nullptr;
		QFutureWatcher<bool>* startupVvoxPreloadWatcher_ = nullptr;

//		QSplitter *mainSplitter;
//		RightPanelWidget *rightPanel;  // インフォ＋辞書パネル
//		RightPanelWidget* leftPanel;
//		InterruptPanelWidget* leftPanel;

//		QToolButton* rightToggleButton;
//		QToolButton* leftToggleButton;

//	    QWidget* centralWidget;
//		QHBoxLayout* centralLayout;

//		QSplitter* splitter;
//		QFrame* leftEdgeFrame;
//		QFrame* rightEdgeFrame;

//		QPointer<QMessageBox> waitingBox;
//        WindowedTextViewer* viewer;
    };

#endif // MAINWINDOW_H
