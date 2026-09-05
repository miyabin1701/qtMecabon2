// profilemanager.h
#pragma once

#include "settingValuesQt.h"
#include <QString>
#include <QStringList>
#include <QSettings>
#include <QMutex>

class ProfileManager
{
public:
    static ProfileManager& instance()
    {
        static ProfileManager s_instance;
        return s_instance;
    }

    // 設定本体
    SettingValues& settings() { return m_settings; }
    const SettingValues& settings() const { return m_settings; }

    // 設定の保存・読込（INI形式）
    void load();
    void save() const;
	void updateMruLineForCurrent(const QString& filePath, int currentLine);
	QString GetCurrentFilePath();
	void SetCurrentFilePath(const QString& filePath);

	// ブックマーク（MRUと別枠、同一ファイル複数登録可）
	void addBookmark(const QString& filePath, int line, const QString& label = QString());
	void removeBookmark(int index);

    // アプリ固有DBの唯一パス（全クラスはここを参照すること）
    static QString confirmDbPath();           // confirm_requests.sqlite
    static QString vocabDbPath();             // vocabulary.sqlite
    static QString contextReadingDbPath();    // context_reading.sqlite
    static QString aiOutputDictPath();        // ai_output_dict.csv（seed直下：辞書ビルド対象に含める）
    static QString misreadReportDir();        // misread_report_*.txt を置くディレクトリ
    static QString forceConfirmDir();         // force_confirm.txt/force_confirm_counts.json を置くディレクトリ
    static QString bertModelDir();            // BERT同形異音語判定モデル(bert_encoder.onnx等)を置くディレクトリ

    // 起動時パス存在チェック（設定済みパスのみ対象、問題があればメッセージ返却）
    static QStringList checkPathSettings();

    // MACアドレスSHA256の先頭8文字（mycorpusファイル名・誤読レポート新規作成時のユニークID用）
    static QString machineCode();

    // QSysInfo::machineUniqueId()（WindowsではレジストリのMachineGuid）をそのまま返す。
    // フォールバックなし（取得できない環境では空文字を返す）。
    // INI別マシン判定専用：MACアドレス構成の変動（NIC増減等）に左右されないようにするため、
    // machineCode()とは別関数にしている。「取得不能→取得不能」は空文字同士の比較になり
    // 「変化なし」として扱われるため、誤ってINITが初期化されることはない。
    static QString machineGuid();

    // mycorpus ファイルパス解決（5000行でローテーション）
    // seedDir: seed ディレクトリのパス
    static QString myCorpusPath(const QString& seedDir);

private:
    ProfileManager() = default;
    ProfileManager(const ProfileManager&) = delete;
    ProfileManager& operator=(const ProfileManager&) = delete;

    SettingValues m_settings;
    mutable QMutex filePathMutex_;
    QString currentFilePath_;
};
