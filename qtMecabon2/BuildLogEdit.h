#ifndef BUILDLOGEDIT_H
#define BUILDLOGEDIT_H

#include <QPlainTextEdit>

class BuildLogEdit : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit BuildLogEdit(QWidget* parent = nullptr);

    void appendLine(const QString& line);
    void setBuildingState(bool building) { building_ = building; }

protected:
	void contextMenuEvent(QContextMenuEvent* event) override;

signals:
    void requestBuildDictionary();
    void requestAbortBuild();
    void requestShowInfoLog();
    void requestTagJump(const QString& filePath, int lineNumber);

private:
    bool building_ = false;

};

#endif // BUILDLOGEDIT_H
