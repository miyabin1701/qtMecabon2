#pragma once

//	buildsysdic.h

#include <QThread>
#include <QObject>

#ifdef Q_OS_WIN
#include <Windows.h>
#endif

class buildSysDic : public QThread
{
    Q_OBJECT

public:
    explicit buildSysDic(QObject *parent = nullptr);

#ifdef Q_OS_WIN
    bool isMakeCompere(wchar_t* pszu16Farst, wchar_t* pszu16Target);
    bool renameModel(wchar_t* pwszFolder, QString& qsNewmodel);
    void append(wchar_t* pwszused, wchar_t* pwszcorpus);
	void runDictIndexFinal();
#else
    bool isMakeCompere(const wchar_t*, const wchar_t*) { return false; }
    bool renameModel(const wchar_t*, QString&) { return false; }
    void append(const wchar_t*, const wchar_t*) {}
	void runDictIndexFinal()
#endif

    void run() override;
};
