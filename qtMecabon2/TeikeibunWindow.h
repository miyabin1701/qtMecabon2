#ifndef TEIKEIBUNWINDOW_H
#define TEIKEIBUNWINDOW_H
#pragma once

#include <QWidget>
#include <QStringList>

class QGridLayout;
class QScrollArea;

class TeikeibunWindow : public QWidget {
    Q_OBJECT
public:
    explicit TeikeibunWindow(QWidget* parent = nullptr);
    ~TeikeibunWindow() override = default;

    void rebuildPhraseButtons(const QStringList& phrases, const QString& bellWavPath);

signals:
    void phraseSelected(const QString& phrase);
    void windowClosedByUser();  // ×ボタンで閉じられた

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QScrollArea* scrollArea_     = nullptr;
    QGridLayout* phraseLayout_   = nullptr;
};

#endif // TEIKEIBUNWINDOW_H
