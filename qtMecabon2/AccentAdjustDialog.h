// AccentAdjustDialog.h
#pragma once

#include <QDialog>
#include <QString>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>

class AccentAdjustDialog : public QDialog {
    Q_OBJECT

public:
    explicit AccentAdjustDialog(const QString& filePath, int lineNumber,
                                const QString& surface, const QString& yomi,
                                const QString& accentStr,
                                QWidget* parent = nullptr);

private slots:
    void onPlay();
    void onAccept();

private:
    void synthesizeAndPlay(int accentType);

    QString filePath_;
    int     lineNumber_;
    QString surface_;
    QString yomi_;
    int     moraCount_;
    int     origAccent_;

    QLabel*      surfaceLabel_;
    QLabel*      yomiLabel_;
    QComboBox*   accentCombo_;   // "LHHH (0型)" 形式
    QPushButton* playBtn_;
    QPushButton* okBtn_;
    QPushButton* cancelBtn_;
};
