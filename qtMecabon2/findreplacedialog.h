#ifndef FINDREPLACEDIALOG_H
#define FINDREPLACEDIALOG_H

#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>

class FindReplaceDialog : public QDialog
{    Q_OBJECT

public:
    explicit FindReplaceDialog(QWidget* parent = nullptr);
    QString searchText() const;
    void setSearchText(const QString& text);

signals:
    void searchRequested(const QString& text, bool forward);
    void replaceRequested(const QString& replacement);
    void replaceAllRequested(const QString& text, const QString& replacement);

private:
    QLineEdit* searchEdit;
    QLineEdit* replaceEdit;
    QPushButton* forwardButton;
    QPushButton* backwardButton;
    QPushButton* replaceButton;
    QPushButton* replaceAllButton;
};

#endif // FINDREPLACEDIALOG_H
