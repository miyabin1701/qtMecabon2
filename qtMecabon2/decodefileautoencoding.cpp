// decodefileautoencoding.cpp
#include "decodefileautoencoding.h"

#include <QFile>
#include <QByteArray>
#include <QString>
#include <QFileInfo>
#include <QMenu>
#include <QContextMenuEvent>
#include <QClipboard>
#include <QGuiApplication>
#include <QStringConverter>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <mlang.h>
//#pragma comment(lib, "mlang.lib")
#pragma comment(lib, "comctl32.lib")  // もし mlang.lib が不要な場合はこちらを使用
#endif

int detectFileCodePage(const QString& filePath) {
    int fallbackCodePage = -1;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return fallbackCodePage;

    QByteArray sample = file.read(2048);

#ifdef _WIN32
    IMultiLanguage2* pML = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_CMultiLanguage, nullptr, CLSCTX_INPROC_SERVER, IID_IMultiLanguage2, (void**)&pML))) {
        DetectEncodingInfo encodingInfo[1] = {};
        int nEnc = 1;
        int bytes = sample.size();
        if (SUCCEEDED(pML->DetectInputCodepage(MLDETECTCP_NONE, 0, sample.data(), &bytes, encodingInfo, &nEnc))) {
            int codePage = encodingInfo[0].nCodePage;
            pML->Release();
            if (codePage == 65001 || codePage == 932 || codePage == 1200 || codePage == 1201)
                return codePage;
            return fallbackCodePage;
        }
        pML->Release();
    }
#else
    if (sample.startsWith("\xEF\xBB\xBF")) return 65001;
    if (sample.startsWith("\xFF\xFE"))     return 1200;
    if (sample.startsWith("\xFE\xFF"))     return 1201;

    int nullCount = 0;
    for (unsigned char c : sample) {
        if (c == 0x00) ++nullCount;
    }
    if (nullCount > sample.size() / 4) return 1200;

    if (sample.contains('\x1B') || sample.contains('\x81')) return 932;
    return 65001;
#endif

    return fallbackCodePage;
}
