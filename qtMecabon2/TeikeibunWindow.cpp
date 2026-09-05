#include "TeikeibunWindow.h"
#include "profilemanager.h"
#include <QGridLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QPushButton>
#include <QCheckBox>
#include <QCloseEvent>
#include <QGuiApplication>
#include <QScreen>

TeikeibunWindow::TeikeibunWindow(QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::WindowStaysOnTopHint)
{
    setWindowTitle(tr("定型文"));
    setAttribute(Qt::WA_DeleteOnClose, false);

    // 右上×ボタンが小さく押しにくいユーザー向けに、大きな終了ボタンも用意する
    auto* closeButton = new QPushButton(tr("終了"));
    closeButton->setFixedHeight(40);
    closeButton->setStyleSheet(
        "QPushButton { font-size: 12pt; border: 1px solid #666; border-radius: 6px; "
        "background-color: #b03030; color: white; }"
        "QPushButton:pressed { background-color: #802020; }");
    connect(closeButton, &QPushButton::clicked, this, &TeikeibunWindow::close);

    scrollArea_ = new QScrollArea(this);
    scrollArea_->setWidgetResizable(true);
    scrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea_->setFrameShape(QFrame::NoFrame);

    auto* container = new QWidget;
    phraseLayout_ = new QGridLayout(container);
    phraseLayout_->setContentsMargins(4, 4, 4, 4);
    phraseLayout_->setSpacing(6);
    phraseLayout_->setColumnStretch(0, 1);
    phraseLayout_->setColumnStretch(1, 1);
    scrollArea_->setWidget(container);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);
    mainLayout->addWidget(closeButton);
    mainLayout->addWidget(scrollArea_);

    const auto& s = ProfileManager::instance().settings().teikeibun;
    rebuildPhraseButtons(s.phrases, s.bellWavPath);
}

void TeikeibunWindow::rebuildPhraseButtons(const QStringList& phrases, const QString& /*bellWavPath*/)
{
    // 既存ボタンを全削除
    QLayoutItem* item;
    while ((item = phraseLayout_->takeAt(0)) != nullptr) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }

    // 2列グリッドで配置（各フレーズにループ再生チェックボックスを付与）
    const QStringList& loopPhrases = ProfileManager::instance().settings().teikeibun.loopPhrases;
    for (int i = 0; i < phrases.size(); ++i) {
        const QString& phrase = phrases[i];

        auto* cell = new QWidget;
        cell->setFixedHeight(50);
        auto* cellLayout = new QHBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(4);

        auto* btn = new QPushButton(phrase);
        btn->setFixedHeight(50);
        btn->setStyleSheet(
            "QPushButton { font-size: 13pt; border: 1px solid #666; border-radius: 6px; "
            "background-color: #2a6ebc; color: white; }"
            "QPushButton:pressed { background-color: #1a4e9c; }");
        connect(btn, &QPushButton::clicked, this, [this, phrase]() {
            emit phraseSelected(phrase);
        });

        auto* loopCheck = new QCheckBox();
        loopCheck->setToolTip(tr("チェック時: このフレーズを再生した後、呼び鈴とこのフレーズを繰り返し再生します"));
        loopCheck->setChecked(loopPhrases.contains(phrase));
        connect(loopCheck, &QCheckBox::toggled, this, [phrase](bool checked) {
            auto& s = ProfileManager::instance().settings().teikeibun;
            if (checked) {
                if (!s.loopPhrases.contains(phrase)) s.loopPhrases << phrase;
            } else {
                s.loopPhrases.removeAll(phrase);
            }
            ProfileManager::instance().save();
        });

        cellLayout->addWidget(btn, 1);
        cellLayout->addWidget(loopCheck, 0);

        phraseLayout_->addWidget(cell, i / 2, i % 2);
    }

    // 行数 = ceil(phrases.size() / 2)
    int rows = (phrases.size() + 1) / 2;
    int needed = rows * (50 + 6) + 12 + 12 + (40 + 6);  // +終了ボタン分
    int screenH = 400;
    if (auto* screen = QGuiApplication::primaryScreen())
        screenH = screen->availableGeometry().height() * 80 / 100;
    resize(560, qMin(needed, screenH));
}

void TeikeibunWindow::closeEvent(QCloseEvent* event)
{
    ProfileManager::instance().settings().teikeibun.windowGeometry = saveGeometry();
    ProfileManager::instance().save();
    emit windowClosedByUser();
    event->accept();
}
