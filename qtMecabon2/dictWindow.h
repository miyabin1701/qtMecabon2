#pragma once

#include <QWidget>
#include <QPlainTextEdit>
#include <QString>

class DictWindow : public QWidget  {
    Q_OBJECT

public:
    explicit DictWindow(QWidget* parent = nullptr);
    void showEntryFor(const QString& word);  // 語彙を受け取って表示

	void onSearchCsvForSelectedWord(const QString& word);
//	void appendText(const QString& text);
//	void clearText();

private:
    QPlainTextEdit* logEdit_;
};
