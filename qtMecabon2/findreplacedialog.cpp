// FindReplaceDialog.cpp
#include "findreplacedialog.h"


FindReplaceDialog::FindReplaceDialog(QWidget* parent)
    : QDialog(parent, Qt::Tool)  // ← ここで Qt::Tool を指定
{
    setWindowTitle(tr("検索と置換"));
    setModal(false);

    QVBoxLayout* mainLayout = new QVBoxLayout(this);

    QHBoxLayout* searchLayout = new QHBoxLayout;
    searchLayout->addWidget(new QLabel(tr("検索文字列:"), this));
    searchEdit = new QLineEdit(this);
    searchLayout->addWidget(searchEdit);
    mainLayout->addLayout(searchLayout);

    QHBoxLayout* replaceLayout = new QHBoxLayout;
    replaceLayout->addWidget(new QLabel(tr("置換文字列:"), this));
    replaceEdit = new QLineEdit(this);
    replaceLayout->addWidget(replaceEdit);
    mainLayout->addLayout(replaceLayout);

    QHBoxLayout* buttonLayout = new QHBoxLayout;
    forwardButton = new QPushButton(tr("↓検索"), this);
    backwardButton = new QPushButton(tr("↑検索"), this);
    replaceButton = new QPushButton(tr("置換"), this);
    replaceAllButton = new QPushButton(tr("すべて置換"), this);

    buttonLayout->addWidget(forwardButton);
    buttonLayout->addWidget(backwardButton);
    buttonLayout->addWidget(replaceButton);
    buttonLayout->addWidget(replaceAllButton);
    mainLayout->addLayout(buttonLayout);
    // FindReplaceDialog.cpp の constructor に追加
//    setWindowFlags(windowFlags() | Qt::Tool);

    connect(forwardButton, &QPushButton::clicked, this, [this]() {
        emit searchRequested(searchEdit->text(), true);
    });
    connect(backwardButton, &QPushButton::clicked, this, [this]() {
        emit searchRequested(searchEdit->text(), false);
    });
    connect(replaceButton, &QPushButton::clicked, this, [this]() {
        emit replaceRequested(replaceEdit->text());
    });
    connect(replaceAllButton, &QPushButton::clicked, this, [this]() {
        emit replaceAllRequested(searchEdit->text(), replaceEdit->text());
    });

    resize(420, 130);
}

QString FindReplaceDialog::searchText() const {
    return searchEdit->text();
}

void FindReplaceDialog::setSearchText(const QString& text) {
    searchEdit->setText(text);
    searchEdit->selectAll();  // すぐ置き換えできるように選択状態に
}

