// profilemanager.cpp
#include "profilemanager.h"
#include "VoiceVoxCoreWrapper.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaType>
#include <QNetworkInterface>
#include <QCryptographicHash>
#include <QFile>
#include <QTextStream>
#include <QDateTime>
#include <QSysInfo>
#include <QDir>

// static ローカル関数は廃止。ProfileManager::machineCode() を使うこと。

QString ProfileManager::machineCode()
{
    // 全NICのMACアドレスを収集してソートし、SHA256ハッシュの先頭16文字を返す
    // ※INI保存値との互換性のため16文字固定（変更不可）
    static QString cached;
    if (!cached.isEmpty()) return cached;
    QStringList macs;
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        QString mac = iface.hardwareAddress();
        if (!mac.isEmpty() && mac != "00:00:00:00:00:00")
            macs << mac;
    }
    macs.sort();
    QByteArray hash = QCryptographicHash::hash(macs.join(',').toUtf8(), QCryptographicHash::Sha256);
    cached = QString::fromLatin1(hash.toHex()).left(16);
    return cached;
}

QString ProfileManager::machineGuid()
{
    // フォールバックなし。取得できなければ空文字を返す（MACアドレス方式のような
    // 実行毎のブレを避けるため、あえて代替手段を用意しない）。
    static QString cached;
    static bool computed = false;
    if (!computed) {
        cached = QString::fromLatin1(QSysInfo::machineUniqueId().toHex());
        computed = true;
    }
    return cached;
}

Q_DECLARE_METATYPE(MruEntry)

QString defaultSafeDir(const QString& path)
{
    auto validPath = [](const QString& s) {
        return !s.trimmed().isEmpty();  // 必要に応じて QFileInfo(s).exists() にもできる
    };

#if defined(Q_OS_WIN)
    return validPath(path) ? path : "./";
#else
    return validPath(path) ? path : QDir::currentPath();
#endif
}


void ProfileManager::load()
{
    QString path = QFileInfo(QCoreApplication::applicationFilePath()).absolutePath() + "/" + QCoreApplication::applicationName() + ".ini";

    // 別マシンの設定ファイルなら削除してデフォルト値で起動
    // ※MachineGuidはフォールバックなし（machineGuid()参照）。取得不能同士（空文字同士）の
    // 比較は「変化なし」扱いになるため、取得できない環境で誤ってINIが初期化されることはない。
    {
        QString currentCode = ProfileManager::machineGuid();
        QSettings chk(path, QSettings::IniFormat);
        QString storedCode = chk.value("machine/checkCode").toString();
        if (!storedCode.isEmpty() && storedCode != currentCode) {
#ifndef QT_DEBUG
            // 別マシン → INIを削除（以降の load 処理でデフォルト値が使われる）
            QFile::remove(path);
#endif
        }
    }

    QSettings ini(path, QSettings::IniFormat);

    auto& s = m_settings;

    // operationalSetting
    s.oper.soundOutputSkip = ini.value("oper/soundOutputSkip", false).toBool();
    s.oper.displayMagnify = ini.value("oper/displayMagnify", 100).toInt();
    s.oper.currentPlayFileLine = ini.value("oper/currentPlayFileLine", -1).toInt();
    s.oper.currentPlayFile = ini.value("oper/currentPlayFile", "").toString();
    s.oper.editorFontSize = ini.value("oper/editorFontSize", 16).toInt();
    s.oper.volumeDialValue = ini.value("oper/volumeDialValue", 100).toInt();
	s.needDictIndexRetry = ini.value("dictionary/needDictIndexRetry", false).toBool();
	s.oper.WakatiCorrctGeo = ini.value("oper/WakatiCorrection/geometry").toByteArray();

	// メイン・インフォメーションウインドウの位置・サイズ（x/y/width/heightをそのまま
	// ini値として保存。おかしくなった場合はiniファイルを直接編集して直せる）
	s.oper.mainWindowX = ini.value("oper/mainWindowX", -1).toInt();
	s.oper.mainWindowY = ini.value("oper/mainWindowY", -1).toInt();
	s.oper.mainWindowWidth = ini.value("oper/mainWindowWidth", -1).toInt();
	s.oper.mainWindowHeight = ini.value("oper/mainWindowHeight", -1).toInt();

	s.oper.infoWindowX = ini.value("oper/infoWindowX", -1).toInt();
	s.oper.infoWindowY = ini.value("oper/infoWindowY", -1).toInt();
	s.oper.infoWindowWidth = ini.value("oper/infoWindowWidth", 640).toInt();
	s.oper.infoWindowHeight = ini.value("oper/infoWindowHeight", 300).toInt();
	s.oper.webNovelFetchDialogOpacityPercent = ini.value("oper/webNovelFetchDialogOpacityPercent", 35).toInt();
	s.oper.novelSaveFolder = defaultSafeDir(ini.value("oper/novelSaveFolder",
	    QCoreApplication::applicationDirPath() + "/novels").toString());
	// Empty means disabled. Do not pass this optional search root through
	// defaultSafeDir(), which converts an empty Windows path to "./".
	s.oper.aiVocabularyNovelFolder =
	    ini.value("oper/aiVocabularyNovelFolder", QString()).toString().trimmed();

    s.oper.mruFiles.clear();
    int mruCount = ini.beginReadArray("oper/mruFiles");
    for (int i = 0; i < mruCount; ++i) {
        ini.setArrayIndex(i);
        MruEntry entry;
        entry.filePath = ini.value("filePath").toString();
        entry.lastLine = ini.value("lastLine", -1).toInt();
        s.oper.mruFiles.append(entry);
    }
    ini.endArray();

    s.oper.bookmarks.clear();
    int bookmarkCount = ini.beginReadArray("oper/bookmarks");
    for (int i = 0; i < bookmarkCount; ++i) {
        ini.setArrayIndex(i);
        BookmarkEntry entry;
        entry.filePath = ini.value("filePath").toString();
        entry.line     = ini.value("line", -1).toInt();
        entry.label    = ini.value("label").toString();
        entry.dateTime = ini.value("dateTime").toString();
        s.oper.bookmarks.append(entry);
    }
    ini.endArray();

    // otherSetting
    s.other.selBackColorBlack = ini.value("other/selBackColorBlack", false).toBool();
    s.other.displayOutputOffThenPause = ini.value("other/displayOutputOffThenPause", false).toBool();
    // 記号読みテーブル：iniに保存済みの場合のみ上書き（未保存＝初回起動時はコード側のデフォルト値を維持）
    if (ini.contains("other/symbolReadingTable/size")) {
        s.other.symbolReadingTable.clear();
        int symbolCount = ini.beginReadArray("other/symbolReadingTable");
        for (int i = 0; i < symbolCount; ++i) {
            ini.setArrayIndex(i);
            SymbolReadingEntry entry;
            entry.symbol  = ini.value("symbol").toString();
            entry.reading = ini.value("reading").toString();
            s.other.symbolReadingTable.append(entry);
        }
        ini.endArray();
    }
    s.other.infoWinLines = ini.value("other/infoWinLines", 1000).toInt();
    s.other.editorPath = defaultSafeDir(ini.value("other/editorPath", "notepad++.exe").toString());
    s.other.editorTagjumpCommand = ini.value("other/editorTagjumpCommand", "-n%l %f").toString();
    // 旧版のRAM DISK設定を汎用テンポラリフォルダー設定へ移行する。
    // RAMディスクを使わないPCでも動くよう、既定値はOSの一時フォルダー配下とする。
    const QString defaultTempFolder = QDir::cleanPath(QDir::tempPath() + "/qtMecabon2");
    const QString configuredTempFolder = ini.contains("other/tempFolderPath")
        ? ini.value("other/tempFolderPath").toString()
        : ini.value("other/ramDiskPath", defaultTempFolder).toString();
    const QString requestedTempFolder = configuredTempFolder.trimmed();
    s.other.tempFolderPath = requestedTempFolder.isEmpty()
        ? defaultTempFolder
        : QDir::cleanPath(requestedTempFolder);
    if (!QDir().mkpath(s.other.tempFolderPath)) {
        s.other.tempFolderPath = defaultTempFolder;
        QDir().mkpath(s.other.tempFolderPath);
    }
    s.other.showReadingLog = ini.value("other/showReadingLog", true).toBool();
    s.other.infoLogFileEnabled = ini.value("other/infoLogFileEnabled", false).toBool();
    s.other.infoLogFilePath = ini.value("other/infoLogFilePath", "").toString();
    s.other.misreadReportBookmarkChecked = ini.value("other/misreadReportBookmarkChecked", false).toBool();
    s.other.misreadPostProcessingEnabled = ini.value("other/misreadPostProcessingEnabled", true).toBool();
    s.other.misreadAutoCollectionEnabled = ini.value("other/misreadAutoCollectionEnabled", false).toBool();

    // mecabSetting
    QString baseDir = QCoreApplication::applicationDirPath();

    // Juman++/NEologdは別途ダウンロードして配置してもらう想定（README参照）。
    // デフォルトの配置先フォルダを初回から用意しておくことで、ユーザーが迷わず置ける
    // ようにする（既に存在する場合や書き込み不可でもmkpathは無害）。
    QDir().mkpath(baseDir + "/jumanpp");
    QDir().mkpath(baseDir + "/neologd");
    QDir().mkpath(baseDir + "/vvm");

    s.mecab.mecabPath = defaultSafeDir(ini.value("mecab/mecabPath", baseDir + "/mecab.exe").toString());
    s.mecab.systemDictionaryFolder = defaultSafeDir(ini.value("mecab/systemDictionaryFolder", baseDir + "/work/final").toString());
    s.mecab.userDictionaryPath = defaultSafeDir(ini.value("mecab/userDictionaryPath", "").toString());
    s.mecab.userDictionaryCsvPath = defaultSafeDir(ini.value("mecab/userDictionaryCsvPath", "").toString());
    s.mecab.systemDictionaryBuildFolder = defaultSafeDir(ini.value("mecab/systemDictionaryBuildFolder", baseDir + "/work").toString());
    s.mecab.neologdCsvDir = defaultSafeDir(ini.value("mecab/neologdCsvDir", baseDir + "/neologd").toString());
    s.mecab.corpusChunkSize = ini.value("mecab/corpusChunkSize", 200000).toInt();
    s.mecab.neologdDlGuideSeen = ini.value("mecab/neologdDlGuideSeen", false).toBool();
//    s.mecab.setDictionary = ini.value("mecab/setDictionary", QChar()).toString().isEmpty() ? QChar() : ini.value("mecab/setDictionary").toString().at(0);
//    s.mecab.setDonCsvDictionary = ini.value("mecab/setDonCsvDictionary", QChar()).toString().isEmpty() ? QChar() : ini.value("mecab/setDonCsvDictionary").toString().at(0);

    // sapiSetting
    s.sapi.rate = ini.value("sapi/rate", 0).toInt();
    s.sapi.volume = ini.value("sapi/volume", 100).toInt();
    s.sapi.voiceName = ini.value("sapi/voiceName", "").toString();
    s.sapi.muonZan = ini.value("sapi/muonZan", 0).toInt();
    s.sapi.voicevox4sapiRunPath = ini.value("sapi/voicevox4sapiRunPath", "").toString();
    s.sapi.outputMode = ini.value("sapi/outputMode", 0).toInt();

    // aqtk10Setting
    s.aqtk.speed = ini.value("aqtk/speed", 100).toInt();
    s.aqtk.step = ini.value("aqtk/step", 100).toInt();
    s.aqtk.high = ini.value("aqtk/high", 0).toInt();
    s.aqtk.accent = ini.value("aqtk/accent", 100).toInt();
    s.aqtk.step2 = ini.value("aqtk/step2", 100).toInt();
    s.aqtk.volume = ini.value("aqtk/volume", 100).toInt();
    s.aqtk.voiceIndex = ini.value("aqtk/voiceIndex", 0).toInt();

    // voicevoxcoreSetting
    s.vvox.corePath = defaultSafeDir(ini.value("vvox/corePath", "").toString());
    s.vvox.vvmDir = defaultSafeDir(ini.value("vvox/vvmDir",
        ini.value("vvox/modelJsonPath", baseDir + "/vvm").toString()).toString());
    s.vvox.speakerId = ini.value("vvox/speakerId", 1).toInt();
    s.vvox.volume = ini.value("vvox/volume", 1.0).toDouble();
    s.vvox.speed = ini.value("vvox/speed", 1.0).toDouble();
    s.vvox.pitch = ini.value("vvox/pitch", 0.0).toDouble();
    s.vvox.intonation = ini.value("vvox/intonation", 1.0).toDouble();
    s.vvox.useGpu = ini.value("vvox/useGpu", false).toBool();

// aiSetting
    QString fasttextmodelDir = baseDir + "/fasttext_models/";
    s.fasttext.fasttextModelPath = defaultSafeDir(ini.value("fasttext/fasttextModelPath", fasttextmodelDir).toString());
    s.fasttext.labelDefinitionCsv = ini.value("fasttext/labelDefinitionCsv", "").toString();
    s.fasttext.threshold = ini.value("fasttext/threshold", 70).toInt();
    s.fasttext.autoCorrection = ini.value("fasttext/autoCorrection", false).toBool();

    QString llamamodelDir = baseDir + "/llama_models/";
	s.llama.llamaExePath = defaultSafeDir(ini.value("llama/llamaExePath", baseDir + "/llama.dll").toString());
	s.llama.modelPath = defaultSafeDir(ini.value("llama/modelPath", llamamodelDir).toString());
	s.llama.contextLength = ini.value("llama/contextLength", 512).toInt();
	s.llama.predictTokens = ini.value("llama/predictTokens", 32).toInt();
	s.llama.temperature = ini.value("llama/temperature", 0.8f).toFloat();
	s.llama.enabled = ini.value("llama/enabled", false).toBool();

	s.koujien.koujienExePath      = ini.value("koujien/exePath",      "").toString();
	s.koujien.koujienDataPath     = ini.value("koujien/dataPath",     "").toString();
	s.koujien.koujienSearchOption = ini.value("koujien/searchOption", "/8 /M=e").toString();
	{
		// 静的な参照辞書（更新はほぼ無く、アプリからは読み取り専用）は
		// 実行時に書き換わるDB群（work/final/db/、HDD可）とは異なり、
		// exeと同じフォルダ（SSD想定）の dbStatic/ にまとめる。
		const QString dbStaticDir = baseDir + "/dbStatic/";
		s.koujien.jmdictDbPath = ini.value("koujien/jmdictDbPath",
		                                    dbStaticDir + "jmdict.sqlite").toString();
		s.koujien.aozoraDbPath = ini.value("koujien/aozoraDbPath",
		                                    dbStaticDir + "aozora_corpus.sqlite").toString();
	}
	s.koujien.jmdictEnabled      = ini.value("koujien/jmdictEnabled",      true).toBool();
	s.koujien.aozoraEnabled      = ini.value("koujien/aozoraEnabled",      true).toBool();

	// 実行時更新DBは辞書構築フォルダー配下へ置き、特定ドライブに依存させない。
	s.sql.dbFilePath = QDir::cleanPath(
	    s.mecab.systemDictionaryBuildFolder + "/final/db/vocabulary.sqlite");

	{
		const QString jumanDir = baseDir + "/jumanpp/";
		s.jyuman.jumanExePath = ini.value("juman/exePath",
		                                   jumanDir + "jumanpp_v2.exe").toString();
		s.jyuman.jumanOptions = ini.value("juman/options",
		                                   "--config=" + jumanDir + "libexec/jumandic.conf").toString();
		s.jyuman.jumanDicPath = ini.value("juman/dicPath", "").toString();
	}
	s.jyuman.jumanEnabled     = ini.value("juman/enabled",     false).toBool();
	s.jyuman.jumanDlGuideSeen = ini.value("juman/dlGuideSeen", false).toBool();

    s.morphologyTest.exePath = ini.value("morphologyTest/exePath", "").toString();
    s.morphologyTest.options = ini.value("morphologyTest/options", "").toString();
    s.morphologyTest.timeoutMs = ini.value("morphologyTest/timeoutMs", 5000).toInt();
    s.morphologyTest.enabled = ini.value("morphologyTest/enabled", false).toBool();

    // claudeApiSetting
    s.claude.apiKey  = ini.value("claude/apiKey",  "").toString();
    // Claude API連携は未デバッグのため現在は使用不可。旧INIがtrueでも有効化しない。
    s.claude.enabled = false;
    s.claude.model   = ini.value("claude/model",  "claude-haiku-4-5-20251001").toString();

    // teikeibunSetting
    s.teikeibun.enabled = ini.value("teikeibun/enabled", false).toBool();
    {
        int phraseCount = ini.beginReadArray("teikeibun/phrases");
        s.teikeibun.phrases.clear();
        if (phraseCount == 0) {
            s.teikeibun.phrases = {
                "お水が欲しいです",
                "お腹が減りました",
                "吸引してください",
                "床ずれ対処お願いします",
                "下の対処お願いします",
                "起こしてください",
                "寝かせてください",
                "ありがとう",
                "いつもありがとう",
                "ごめんなさい",
            };
        } else {
            for (int i = 0; i < phraseCount; ++i) {
                ini.setArrayIndex(i);
                s.teikeibun.phrases << ini.value("text").toString();
            }
        }
        ini.endArray();
    }
    s.teikeibun.loopPhrases    = ini.value("teikeibun/loopPhrases").toStringList();
    s.teikeibun.bellWavPath    = ini.value("teikeibun/bellWavPath",  "").toString();
    s.teikeibun.bellVolume     = ini.value("teikeibun/bellVolume",    80).toInt();
    s.teikeibun.bellFadeInMs   = ini.value("teikeibun/bellFadeInMs",   0).toInt();
    s.teikeibun.phraseVolume   = ini.value("teikeibun/phraseVolume", 100).toInt();
    s.teikeibun.audioDevice    = ini.value("teikeibun/audioDevice",   "").toString();
    s.teikeibun.windowGeometry = ini.value("teikeibun/windowGeometry").toByteArray();

    // 現在の公開構成はVOICEVOX Core専用。旧INIのSAPI指定もここで移行する。
    // SAPI実装は将来の再検証用に残すが、設定画面からは選択できない。
    s.ttsSelector = TTSNAME::VVoxCore;
    ini.setValue("system/ttsSelector", static_cast<int>(TTSNAME::VVoxCore));

    // マシン固有チェックコードを記録（初回 or 別マシンからのリセット後）
    if (ini.value("machine/checkCode").toString() != ProfileManager::machineGuid()) {
        ini.setValue("machine/checkCode", ProfileManager::machineGuid());
    }
}

void ProfileManager::save() const
{
    QString path = QFileInfo(QCoreApplication::applicationFilePath()).absolutePath() + "/" + QCoreApplication::applicationName() + ".ini";
    QSettings ini(path, QSettings::IniFormat);

    const auto& s = m_settings;

    ini.setValue("oper/soundOutputSkip", s.oper.soundOutputSkip);
    ini.setValue("oper/displayMagnify", s.oper.displayMagnify);
    ini.setValue("oper/currentPlayFileLine", s.oper.currentPlayFileLine);
    ini.setValue("oper/currentPlayFile", s.oper.currentPlayFile);
    ini.setValue("oper/editorFontSize", s.oper.editorFontSize);
    ini.setValue("oper/volumeDialValue", s.oper.volumeDialValue);
	ini.setValue("dictionary/needDictIndexRetry", s.needDictIndexRetry);
	ini.setValue("oper/WakatiCorrection/geometry", s.oper.WakatiCorrctGeo);

	ini.setValue("oper/mainWindowX", s.oper.mainWindowX);
	ini.setValue("oper/mainWindowY", s.oper.mainWindowY);
	ini.setValue("oper/mainWindowWidth", s.oper.mainWindowWidth);
	ini.setValue("oper/mainWindowHeight", s.oper.mainWindowHeight);

	ini.setValue("oper/infoWindowX", s.oper.infoWindowX);
	ini.setValue("oper/infoWindowY", s.oper.infoWindowY);
	ini.setValue("oper/infoWindowWidth", s.oper.infoWindowWidth);
	ini.setValue("oper/infoWindowHeight", s.oper.infoWindowHeight);
	ini.setValue("oper/webNovelFetchDialogOpacityPercent", s.oper.webNovelFetchDialogOpacityPercent);
	ini.setValue("oper/novelSaveFolder", s.oper.novelSaveFolder);
	ini.setValue("oper/aiVocabularyNovelFolder", s.oper.aiVocabularyNovelFolder);

    ini.beginWriteArray("oper/mruFiles");
    for (int i = 0; i < s.oper.mruFiles.size(); ++i) {
        ini.setArrayIndex(i);
        ini.setValue("filePath", s.oper.mruFiles[i].filePath);
        ini.setValue("lastLine", s.oper.mruFiles[i].lastLine);
    }
    ini.endArray();

    ini.beginWriteArray("oper/bookmarks");
    for (int i = 0; i < s.oper.bookmarks.size(); ++i) {
        ini.setArrayIndex(i);
        ini.setValue("filePath", s.oper.bookmarks[i].filePath);
        ini.setValue("line",     s.oper.bookmarks[i].line);
        ini.setValue("label",    s.oper.bookmarks[i].label);
        ini.setValue("dateTime", s.oper.bookmarks[i].dateTime);
    }
    ini.endArray();

    ini.setValue("other/selBackColorBlack", s.other.selBackColorBlack);
    ini.setValue("other/editorPath", s.other.editorPath);
    ini.setValue("other/editorTagjumpCommand", s.other.editorTagjumpCommand);
    ini.setValue("other/displayOutputOffThenPause", s.other.displayOutputOffThenPause);
    ini.beginWriteArray("other/symbolReadingTable");
    for (int i = 0; i < s.other.symbolReadingTable.size(); ++i) {
        ini.setArrayIndex(i);
        ini.setValue("symbol",  s.other.symbolReadingTable[i].symbol);
        ini.setValue("reading", s.other.symbolReadingTable[i].reading);
    }
    ini.endArray();
    ini.setValue("other/tempFolderPath", s.other.tempFolderPath);
    ini.remove("other/ramDiskPath");
    ini.setValue("other/infoWinLines", s.other.infoWinLines);
    ini.setValue("other/showReadingLog", s.other.showReadingLog);
    ini.setValue("other/infoLogFileEnabled", s.other.infoLogFileEnabled);
    ini.setValue("other/infoLogFilePath", s.other.infoLogFilePath);
    ini.setValue("other/misreadReportBookmarkChecked", s.other.misreadReportBookmarkChecked);
    ini.setValue("other/misreadPostProcessingEnabled", s.other.misreadPostProcessingEnabled);
    ini.setValue("other/misreadAutoCollectionEnabled", s.other.misreadAutoCollectionEnabled);

    ini.setValue("mecab/mecabPath", s.mecab.mecabPath);
    ini.setValue("mecab/systemDictionaryFolder", s.mecab.systemDictionaryFolder);
    ini.remove("mecab/unidicCsvDir");
    ini.remove("mecab/unidicDictionaryFolder");
    ini.setValue("mecab/userDictionaryPath", s.mecab.userDictionaryPath);
    ini.setValue("mecab/userDictionaryCsvPath", s.mecab.userDictionaryCsvPath);
    ini.setValue("mecab/systemDictionaryBuildFolder", s.mecab.systemDictionaryBuildFolder);
    ini.setValue("mecab/neologdCsvDir", s.mecab.neologdCsvDir);
    ini.setValue("mecab/corpusChunkSize", s.mecab.corpusChunkSize);
    ini.setValue("mecab/neologdDlGuideSeen", s.mecab.neologdDlGuideSeen);
//    ini.setValue("mecab/setDictionary", QString(s.mecab.setDictionary));
//    ini.setValue("mecab/setDonCsvDictionary", QString(s.mecab.setDonCsvDictionary));

    ini.setValue("sapi/rate", s.sapi.rate);
    ini.setValue("sapi/volume", s.sapi.volume);
    ini.setValue("sapi/voiceName", s.sapi.voiceName);
    ini.setValue("sapi/muonZan", s.sapi.muonZan);
    ini.setValue("sapi/voicevox4sapiRunPath", s.sapi.voicevox4sapiRunPath);
    ini.setValue("sapi/outputMode", s.sapi.outputMode);

    ini.setValue("aqtk/speed", s.aqtk.speed);
    ini.setValue("aqtk/step", s.aqtk.step);
    ini.setValue("aqtk/high", s.aqtk.high);
    ini.setValue("aqtk/accent", s.aqtk.accent);
    ini.setValue("aqtk/step2", s.aqtk.step2);
    ini.setValue("aqtk/volume", s.aqtk.volume);
    ini.setValue("aqtk/voiceIndex", s.aqtk.voiceIndex);

    ini.setValue("vvox/corePath", s.vvox.corePath);
    ini.setValue("vvox/vvmDir", s.vvox.vvmDir);
    ini.setValue("vvox/speakerId", s.vvox.speakerId);
    ini.setValue("vvox/volume", s.vvox.volume);
    ini.setValue("vvox/speed", s.vvox.speed);
    ini.setValue("vvox/pitch", s.vvox.pitch);
    ini.setValue("vvox/intonation", s.vvox.intonation);
    ini.setValue("vvox/useGpu", s.vvox.useGpu);

	ini.setValue("fasttext/fasttextModelPath", s.fasttext.fasttextModelPath);
    ini.setValue("fasttext/labelDefinitionCsv", s.fasttext.labelDefinitionCsv);
    ini.setValue("fasttext/threshold", s.fasttext.threshold);
    ini.setValue("fasttext/autoCorrection", s.fasttext.autoCorrection);

	ini.setValue("llama/llamaExePath", s.llama.llamaExePath);
	ini.setValue("llama/modelPath", s.llama.modelPath);
	ini.setValue("llama/contextLength", s.llama.contextLength);
	ini.setValue("llama/predictTokens", s.llama.predictTokens);
	ini.setValue("llama/temperature", s.llama.temperature);
	ini.setValue("llama/enabled", s.llama.enabled);

	ini.setValue("juman/exePath",      s.jyuman.jumanExePath);
	ini.setValue("juman/options",      s.jyuman.jumanOptions);
	ini.setValue("juman/dicPath",      s.jyuman.jumanDicPath);
	ini.setValue("juman/enabled",      s.jyuman.jumanEnabled);
	ini.setValue("juman/dlGuideSeen",  s.jyuman.jumanDlGuideSeen);

    ini.setValue("morphologyTest/exePath", s.morphologyTest.exePath);
    ini.setValue("morphologyTest/options", s.morphologyTest.options);
    ini.setValue("morphologyTest/timeoutMs", s.morphologyTest.timeoutMs);
    ini.setValue("morphologyTest/enabled", s.morphologyTest.enabled);

    ini.setValue("claude/apiKey",  s.claude.apiKey);
    ini.setValue("claude/enabled", s.claude.enabled);
    ini.setValue("claude/model",   s.claude.model);

	ini.setValue("koujien/exePath",          s.koujien.koujienExePath);
	ini.setValue("koujien/dataPath",         s.koujien.koujienDataPath);
	ini.setValue("koujien/searchOption",     s.koujien.koujienSearchOption);
	ini.setValue("koujien/jmdictDbPath",     s.koujien.jmdictDbPath);
	ini.setValue("koujien/aozoraDbPath",     s.koujien.aozoraDbPath);
	ini.setValue("koujien/jmdictEnabled",    s.koujien.jmdictEnabled);
	ini.setValue("koujien/aozoraEnabled",    s.koujien.aozoraEnabled);

    ini.setValue("system/ttsSelector", static_cast<int>(s.ttsSelector));

    ini.setValue("teikeibun/enabled",       s.teikeibun.enabled);
    ini.beginWriteArray("teikeibun/phrases");
    for (int i = 0; i < s.teikeibun.phrases.size(); ++i) {
        ini.setArrayIndex(i);
        ini.setValue("text", s.teikeibun.phrases[i]);
    }
    ini.endArray();
    ini.setValue("teikeibun/loopPhrases",    s.teikeibun.loopPhrases);
    ini.setValue("teikeibun/bellWavPath",    s.teikeibun.bellWavPath);
    ini.setValue("teikeibun/bellVolume",     s.teikeibun.bellVolume);
    ini.setValue("teikeibun/bellFadeInMs",   s.teikeibun.bellFadeInMs);
    ini.setValue("teikeibun/phraseVolume",   s.teikeibun.phraseVolume);
    ini.setValue("teikeibun/audioDevice",    s.teikeibun.audioDevice);
    ini.setValue("teikeibun/windowGeometry", s.teikeibun.windowGeometry);

    ini.setValue("machine/checkCode", ProfileManager::machineGuid());
}

void ProfileManager::updateMruLineForCurrent(const QString& filePath, int currentLine)
{	auto& s = m_settings;

    // 既存エントリを探して削除
    for (int i = 0; i < s.oper.mruFiles.size(); ++i) {
        if (s.oper.mruFiles[i].filePath == filePath) {
            s.oper.mruFiles.removeAt(i);
            break;
        }
    }

    // 新しいものとして先頭に追加
    MruEntry newEntry;
    newEntry.filePath = filePath;
    newEntry.lastLine = currentLine;
    s.oper.mruFiles.prepend(newEntry);
	const int MAX_MRU_ITEMS = 10;
	while (s.oper.mruFiles.size() > MAX_MRU_ITEMS) {
		s.oper.mruFiles.removeLast();  // 最も古いエントリを削除

	}
}

void ProfileManager::addBookmark(const QString& filePath, int line, const QString& label)
{
    auto& s = m_settings;
    BookmarkEntry entry;
    entry.filePath = filePath;
    entry.line     = line;
    entry.label    = label;
    entry.dateTime = QDateTime::currentDateTime().toString(Qt::ISODate);
    // MRUと異なり重複除去はしない（同一ファイルの複数行を許容）
    s.oper.bookmarks.prepend(entry);
}

void ProfileManager::removeBookmark(int index)
{
    auto& s = m_settings;
    if (index >= 0 && index < s.oper.bookmarks.size())
        s.oper.bookmarks.removeAt(index);
}

QString ProfileManager::GetCurrentFilePath()
{
    QMutexLocker lk(&filePathMutex_);
    return currentFilePath_;
}

void ProfileManager::SetCurrentFilePath(const QString& filePath)
{
    QMutexLocker lk(&filePathMutex_);
    currentFilePath_ = filePath;
}


// 実行時に内容が更新されるDB（ユーザーの利用に伴い随時書き込まれる）は
// final/db/ にまとめる。静的な参照辞書（jmdict/aozora等）は final/dbStatic/
// に分離し、更新頻度の違いを配置場所で明確にする。
QString ProfileManager::confirmDbPath()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/final/db/confirm_requests.sqlite";
    }
    return QCoreApplication::applicationDirPath() + "/db/confirm_requests.sqlite";
}

QString ProfileManager::vocabDbPath()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/final/db/vocabulary.sqlite";
    }
    return QCoreApplication::applicationDirPath() + "/db/vocabulary.sqlite";
}

QString ProfileManager::contextReadingDbPath()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/final/db/context_reading.sqlite";
    }
    return QCoreApplication::applicationDirPath() + "/db/context_reading.sqlite";
}

// BERTモデル一式(bert_encoder.onnx/vocab.txt/head_<surface>.bin)は静的な参照辞書と
// 同様、更新頻度が低くアプリからは読み取り専用のため、jmdict/aozora同様に
// exeと同じフォルダ(SSD想定)のdbStatic/にまとめる(dbStatic/bert/)。
QString ProfileManager::bertModelDir()
{
    return QCoreApplication::applicationDirPath() + "/dbStatic/bert";
}

QString ProfileManager::aiOutputDictPath()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/seed/ai_output_dict.csv";
    }
    return QCoreApplication::applicationDirPath() + "/ai_output_dict.csv";
}

// 誤読レポートも実行時に随時追記されるユーザーデータなので、他のDB群と同様
// exeフォルダ（Release配布物は書き込み不可・exe更新で消える恐れがある）ではなく
// final/db/ にまとめる。
QString ProfileManager::misreadReportDir()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/final/db";
    }
    return QCoreApplication::applicationDirPath() + "/db";
}

// force_confirm.txt（強制確認閾値リスト）/ force_confirm_counts.json（実行時カウント）も同様。
QString ProfileManager::forceConfirmDir()
{
    const QString buildFolder = instance().settings().mecab.systemDictionaryBuildFolder;
    if (!buildFolder.isEmpty()) {
        return buildFolder + "/final/db";
    }
    return QCoreApplication::applicationDirPath() + "/db";
}

QString ProfileManager::myCorpusPath(const QString& seedDir)
{
    constexpr int kMaxLines = 5000;
    const QString code = machineCode();
    for (int n = 1; ; ++n) {
        QString suffix = (n == 1) ? QString() : QString("_%1").arg(n, 3, 10, QLatin1Char('0'));
        QString path = seedDir + "/mycorpus_" + code + suffix + ".txt";
        if (!QFile::exists(path)) return path;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return path;
        int lineCount = 0;
        QTextStream in(&f);
        while (!in.atEnd()) { in.readLine(); ++lineCount; }
        if (lineCount < kMaxLines) return path;
    }
}

QStringList ProfileManager::checkPathSettings()
{
    const SettingValues& s = instance().settings();
    QStringList errors;

    auto check = [&](const QString& label, const QString& path) {
        if (path.isEmpty()) return;
        if (!QFileInfo::exists(path))
            errors << label + ":\n  " + path;
    };

    check("MeCab実行ファイル",       s.mecab.mecabPath);
    check("MeCab辞書フォルダ",       s.mecab.systemDictionaryFolder);
    if (s.jyuman.isJumanEnabled()) {
        check("Juman++実行ファイル", s.jyuman.jumanExePath);
        // --config=<path> を options から抽出してチェック
        const QString prefix = "--config=";
        int idx = s.jyuman.jumanOptions.indexOf(prefix);
        if (idx >= 0) {
            QString confPath = s.jyuman.jumanOptions.mid(idx + prefix.length())
                               .split(' ', Qt::SkipEmptyParts).first();
            check("Juman++設定ファイル", confPath);
        }
    }
    if (s.ttsSelector == TTSNAME::VVoxCore) {
        check("VoiceVox VVMフォルダ", s.vvox.vvmDir);

        // VoiceVoxコアDLL本体、およびONNXランタイムDLLの存在/バージョンチェック、
        // それが要求するVC++再頒布可能パッケージのバージョンチェックは、起動時は
        // 読み上げしない可能性があるためPLAY開始時（WindowedTextEditor::startPlayback）
        // のVoiceVoxチェック直前に移動した。
        // ※s.vvox.corePathは旧APIの名残の未使用設定（設定ダイアログにUIも無い）のため、
        // ここでは元々チェックしていなかった。実際にロードされるDLLパスのチェックは
        // startPlayback側でapplicationDirPath直下の固定パスに対して行う。
    }
    if (!s.other.editorPath.isEmpty())
        check("エディタ実行ファイル", s.other.editorPath);

    return errors;
}
