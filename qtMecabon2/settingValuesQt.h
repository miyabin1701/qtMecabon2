/**
 * @file settingValuesQt.h
 * @brief Qt向け設定データの宣言（QString対応）
 * @author m.kawakami
 * @date 2025/05/26
 */

 #if 1

#ifndef SETTINGVALUESQT_H
#define SETTINGVALUESQT_H

#pragma once
#include <QString>
#include <QMetaType>
#include <QList>
#include <QJsonObject>

enum class TTSNAME {
    SAPI54 = 0,
    AQTK10,
    VVoxCore
};

struct MruEntry {
    QString filePath;
    int lastLine = -1;
};

struct BookmarkEntry {
    QString filePath;
    int line = -1;
    QString label;        // 任意のメモ（未設定なら空）
    QString dateTime;      // 登録日時（ISO 8601文字列）
};

// ユーザー設定の記号読みテーブル1行分（記号→読み）
// 登録されている記号のみ読み上げ対象（未登録は無音／読点扱い）
struct SymbolReadingEntry {
    QString symbol;   // 1文字（全角・半角記号、またはゐ/ゑ等の例外文字）
    QString reading;  // 読み仮名
};

struct OperationalSetting {
	int editorFontSize = 14;
    bool soundOutputSkip = false;
    int displayMagnify = 100;
    int currentPlayFileLine = -1;
    int volumeDialValue = 0;
    QString currentPlayFile;
    QList<MruEntry> mruFiles;
    QList<BookmarkEntry> bookmarks;  // MRUとは別枠、同一ファイル複数登録可
    bool needDictIndexRetry = false;  // 最終辞書インデックスの更新が必要か

    // インフォメーションウインドウ
    int infoWindowX = -1;
    int infoWindowY = -1;
    int infoWindowWidth = 640;
    int infoWindowHeight = 300;

    // 辞書ウインドウ
    int dictWindowX = -1;
    int dictWindowY = -1;
    int dictWindowWidth = 640;
    int dictWindowHeight = 200;

	QByteArray WakatiCorrctGeo;

    // メイン・インフォメーション両ウインドウの位置・サイズ。
    // 以前はQt標準のsaveGeometry()/restoreGeometry()（不透明なバイナリBLOB）を
    // 使っていたが、iniファイルを直接見ても中身が読めず、位置がおかしくなった時に
    // 手で直せなかった。x/y/width/heightをそのままini値として保存する方式に変更。
    int mainWindowX = -1;
    int mainWindowY = -1;
    int mainWindowWidth = -1;
    int mainWindowHeight = -1;

    int webNovelFetchDialogOpacityPercent = 35;  // Web小説取得ダイアログの再生中透明度（スライダーで調整可能）

    // Web小説取得の本文保存先。mecab.systemDictionaryBuildFolder（MeCab辞書ビルド用の
    // 作業フォルダ）とは目的が異なるため独立した設定にしている（辞書ビルドフォルダを
    // 切り替えても小説の保存場所が巻き込まれないように、また逆も同様）。
    // ルビ抽出CSV（辞書ビルド素材）は引き続き mecab.systemDictionaryBuildFolder/seed 配下。
    QString novelSaveFolder;

    // AI学習用の追加語彙検索元。ここに加えて novelSaveFolder 内にTXTがあれば、
    // Web取得小説も同じ収集・学習・テスト候補として使用する。
    QString aiVocabularyNovelFolder;
};

struct OtherSetting {
    bool selBackColorBlack = false;
    bool displayOutputOffThenPause = false;
    // ユーザー設定の記号読みテーブル。登録された記号だけが読み上げ対象になる
    // （一括ON/OFFではなく、この表への登録有無が読み上げ判定を兼ねる）。
    // 初期値は従来ハードコードしていた記号読みをデフォルト登録したもの。
    QList<SymbolReadingEntry> symbolReadingTable = {
        { QStringLiteral("！"), QStringLiteral("ビックリ") },
        { QStringLiteral("？"), QStringLiteral("ハテナ") },
        { QStringLiteral("＃"), QStringLiteral("シャープ") },
        { QStringLiteral("＊"), QStringLiteral("アスタリスク") },
        { QStringLiteral("，"), QStringLiteral("カンマ") },
        { QStringLiteral("．"), QStringLiteral("ドット") },
        { QStringLiteral("／"), QStringLiteral("スラッシュ") },
        { QStringLiteral("："), QStringLiteral("コロン") },
        { QStringLiteral("；"), QStringLiteral("セミコロン") },
        { QStringLiteral("＜"), QStringLiteral("ショーナリ") },
        { QStringLiteral("＝"), QStringLiteral("イコール") },
        { QStringLiteral("＞"), QStringLiteral("ダイナリ") },
        { QStringLiteral("＾"), QStringLiteral("ハット") },
        { QStringLiteral("＿"), QStringLiteral("アンダー") },
        { QStringLiteral("～"), QStringLiteral("チルダ") },
        { QStringLiteral("＠"), QStringLiteral("アットマーク") },
        { QStringLiteral("￥"), QStringLiteral("エン") },
        // 半角記号版（全角と同じ読みで統一。未登録だと辞書側の別読みや未知語処理に回ってしまうため）
        { QStringLiteral("!"), QStringLiteral("ビックリ") },
        { QStringLiteral("?"), QStringLiteral("ハテナ") },
        { QStringLiteral("#"), QStringLiteral("シャープ") },
        { QStringLiteral("*"), QStringLiteral("アスタリスク") },
        { QStringLiteral(","), QStringLiteral("カンマ") },
        { QStringLiteral("."), QStringLiteral("ドット") },
        { QStringLiteral("/"), QStringLiteral("スラッシュ") },
        { QStringLiteral(":"), QStringLiteral("コロン") },
        { QStringLiteral(";"), QStringLiteral("セミコロン") },
        { QStringLiteral("<"), QStringLiteral("ショーナリ") },
        { QStringLiteral("="), QStringLiteral("イコール") },
        { QStringLiteral(">"), QStringLiteral("ダイナリ") },
        { QStringLiteral("^"), QStringLiteral("ハット") },
        { QStringLiteral("_"), QStringLiteral("アンダー") },
        { QStringLiteral("~"), QStringLiteral("チルダ") },
        { QStringLiteral("@"), QStringLiteral("アットマーク") },
        { QStringLiteral("\u00A5"), QStringLiteral("エン") },  // 半角¥（U+00A5、バックスラッシュ0x5Cとは別）
        // 数学記号（MecabParserThreadの未知語記号読みと同じ読みで統一）
        { QStringLiteral("∞"), QStringLiteral("ムゲンダイ") },
        { QStringLiteral("≒"), QStringLiteral("ニアリーイコール") },
        { QStringLiteral("±"), QStringLiteral("プラスマイナス") },
        { QStringLiteral("÷"), QStringLiteral("ワル") },
        { QStringLiteral("√"), QStringLiteral("ルート") },
        { QStringLiteral("≠"), QStringLiteral("ヒトシクナイ") },
        { QStringLiteral("≦"), QStringLiteral("イカ") },
        { QStringLiteral("≧"), QStringLiteral("イジョウ") },
        { QStringLiteral("≤"), QStringLiteral("イカ") },
        { QStringLiteral("≥"), QStringLiteral("イジョウ") },
        { QStringLiteral("∴"), QStringLiteral("ユエニ") },
        { QStringLiteral("∵"), QStringLiteral("ナゼナラバ") },
        // 音符類
        { QStringLiteral("♪"), QStringLiteral("オンプ") },
        { QStringLiteral("♫"), QStringLiteral("オンプ") },
        { QStringLiteral("♬"), QStringLiteral("オンプ") },
        { QStringLiteral("♩"), QStringLiteral("オンプ") },
        // トランプマーク類
        { QStringLiteral("◆"), QStringLiteral("ダイヤ") },
        { QStringLiteral("♦"), QStringLiteral("ダイヤ") },
        { QStringLiteral("♣"), QStringLiteral("クラブ") },
        { QStringLiteral("♠"), QStringLiteral("スペード") },
        { QStringLiteral("♥"), QStringLiteral("ハート") },
        // ダッシュ類（言い淀み・尻切れ表現。読点扱いでポーズにする。VoiceVoxのkana文法では
        // カタカナ/'/_/以外の文字は解析エラーになるため、テーブル未登録だと"—"がそのまま
        // kana文字列に混入してVoiceVox側で解析失敗（result=13）を起こす）
        { QStringLiteral("\u2014"), QStringLiteral("、") },  // EM DASH「—」
    };
    int infoWinLines = 1000;
    QString tempFolderPath;
    QString editorPath;
    QString editorTagjumpCommand;
    bool showReadingLog = true;  // 読み解析ログをInfoWindowに表示（診断用）
    bool infoLogFileEnabled = false;  // InfoWindow表示内容を指定ファイルへ追記
    QString infoLogFilePath;           // 空なら有効化時に日時入り既定名を提示
    bool misreadReportBookmarkChecked = false;  // 誤読レポートダイアログの「この位置をブックマークに追加」チェック状態を記憶
    bool misreadPostProcessingEnabled = true;  // 読み上げ後の誤読峻別処理
    bool misreadAutoCollectionEnabled = false; // 登録済み誤読語彙の出現例を学習用FIFOへ自動収集
};

struct MecabSetting {
    QString mecabPath;
    QString systemDictionaryFolder;
    QString userDictionaryPath;
    QString userDictionaryCsvPath;
    QString systemDictionaryBuildFolder;
    QString neologdCsvDir;   // NEologd CSV ソースディレクトリ（空なら変換スキップ）
    int corpusChunkSize = 200000;  // corpus_large チャンクサイズ（成功時に自動更新）
    bool    neologdDlGuideSeen = false; // NEologd DL案内を表示済みか
};

struct SapiSetting {
    int rate = 0;
    int volume = 100;
    QString voiceName;
    int muonZan = 0;
    QString voicevox4sapiRunPath;
    int outputMode = 0;
};

struct Aqtk10Setting {
    int speed = 100;
    int step = 100;
    int high = 0;
    int accent = 100;
    int step2 = 100;
    int volume = 100;
    int voiceIndex = 0;
};

struct VoiceVoxCoreSetting {
    QString corePath;
    QString vvmDir;        // VVM モデルフォルダ（0.16.x、フォルダ内の*.vvmを全ロード）
    int speakerId = 1;
    float volume = 1.0f;
    float speed = 1.0f;
    float pitch = 0.0f;
    float intonation = 1.0f;
    bool useGpu = false;
};

struct AiFastTextSetting {
    QString fasttextModelPath;
    QString labelDefinitionCsv;
    int threshold = 70;
    bool autoCorrection = false;
};

struct AiLlamaCppSetting {
    QString llamaExePath;           // 実行ファイルパス
    QString modelPath;             // 使用するモデルファイル
    int contextLength = 512;       // コンテキスト長（token数）
    int predictTokens = 32;        // 最大生成トークン数
    float temperature = 0.8f;      // 温度パラメータ
    bool enabled = true;           // 有効フラグ（falseなら使用しない）
};


struct KoujienSetting {
    QString koujienExePath;       // ebwinc.exe のパス（空なら広辞苑検索を無効化）
    QString koujienDataPath;      // EB データディレクトリ（空なら広辞苑検索を無効化）
    QString koujienSearchOption;  // /8 /M=e など
    QString jmdictDbPath;         // jmdict.sqlite のパス（デフォルト: <appDir>/dicts/jmdict.sqlite）
    bool    jmdictEnabled = true; // JMdict 使用フラグ
    QString aozoraDbPath;         // aozora_corpus.sqlite のパス（デフォルト: <appDir>/dicts/aozora_corpus.sqlite）
    bool    aozoraEnabled = true; // 青空コーパス使用フラグ

    bool isKojienEnabled() const { return !koujienExePath.isEmpty() && !koujienDataPath.isEmpty(); }
    bool isJmdictEnabled() const { return jmdictEnabled && !jmdictDbPath.isEmpty(); }
    bool isAozoraEnabled() const { return aozoraEnabled && !aozoraDbPath.isEmpty(); }
};


struct DbSetting {
    QString dbFilePath;   // SQLite DBのフルパス
    bool autoRegister;    // 未登録語彙の自動登録
    int fifoLimit;        // FIFOの最大保持件数

    void loadFromJson(const QJsonObject &json) {
        dbFilePath    = json["dbFilePath"].toString();
        autoRegister  = json["autoRegister"].toBool();
        fifoLimit     = json["fifoLimit"].toInt();
    }

    void saveToJson(QJsonObject &json) const {
        json["dbFilePath"]   = dbFilePath;
        json["autoRegister"] = autoRegister;
        json["fifoLimit"]    = fifoLimit;
    }
};


struct JumanppSetting {
    QString jumanExePath;           // jumanpp_v2.exe のパス（デフォルト: <appDir>/jumanpp/jumanpp_v2.exe）
    QString jumanDicPath;           // 辞書パス（未使用予約）
    QString jumanOptions;           // --config= などのオプション
    bool    jumanEnabled = false;   // 任意機能。新規環境では未導入時の警告を避けるため無効
    bool    jumanDlGuideSeen = false; // インストール案内を表示済みか

    bool isJumanEnabled() const { return jumanEnabled && !jumanExePath.isEmpty(); }
};

struct MorphologyTestSetting {
    QString exePath;              // テスト対象の形態素解析プログラム
    QString options;              // QProcess::splitCommandで分割するコマンドラインオプション
    int timeoutMs = 5000;         // 1回の解析待ち時間
    bool enabled = false;         // 比較解析を有効にする

    bool isEnabled() const { return enabled && !exePath.isEmpty(); }
};

struct TeikeibunSetting {
    bool enabled = false;
    QStringList phrases;
    QStringList loopPhrases;  // このフレーズを再生後、要呼び鈴＆フレーズをループ再生する（フレーズ文字列で照合）
    QString bellWavPath;
    int bellVolume = 80;
    int bellFadeInMs = 0;
    int phraseVolume = 100;
    QString audioDevice;
    QByteArray windowGeometry;
};

struct ClaudeApiSetting {
    QString apiKey;                                      // API キー
    bool    enabled = false;                            // 使用フラグ
    QString model   = "claude-haiku-4-5-20251001";     // モデルID（読み判定は Haiku で十分）
};

struct SettingValues {
    TTSNAME ttsSelector = TTSNAME::VVoxCore;
    OperationalSetting oper;
    OtherSetting other;
    MecabSetting mecab;
    SapiSetting sapi;
    Aqtk10Setting aqtk;
    VoiceVoxCoreSetting vvox;
    AiFastTextSetting fasttext;
    AiLlamaCppSetting llama;
	KoujienSetting koujien;
	DbSetting sql;
	JumanppSetting jyuman;
    MorphologyTestSetting morphologyTest;
    TeikeibunSetting teikeibun;
    ClaudeApiSetting claude;
	bool	needDictIndexRetry = false;
};

#endif // SETTINGVALUESQT_H

 #else

#ifndef SETTINGVALUESQT_H
#define SETTINGVALUESQT_H

#include <QString>
#include <QMetaType>
#include <QList>

enum class TTSNAME {
    SAPI54 = 0,
    AQTK10,
    VVoxCore
};

struct MruEntry {
    QString filePath;
    int lastLine = -1;
};

struct OperationalSetting {
    int windowX = -1;
    int windowY = -1;
    int windowWidth = -1;
    int windowHeight = -1;
    bool soundOutputSkip = false;
    int displayMagnify = 100;
    int currentPlayFileLine = -1;
	int volumeDialValue = 0;
    QString currentPlayFile;
    QList <MruEntry> mruFiles;  // 

    // ↓ インフォメーションウインドウ
    int infoWindowX = -1;
    int infoWindowY = -1;
    int infoWindowWidth = 640;
    int infoWindowHeight = 300;

    // 辞書ウインドウ
    int dictWindowX = -1;
    int dictWindowY = -1;
    int dictWindowWidth = 640;
    int dictWindowHeight = 200;
};

struct OtherSetting {
    bool selBackColorBlack = false;
    bool displayOutputOffThenPause = false;
    bool symbolSpeakingOff = false;
    int infoWinLines = 1000;
    QString tempFolderPath;
    QString editorPath;
    QString editorTagjumpCommand;
};

struct MecabSetting {
    QString mecabPath;
    QString systemDictionaryFolder;
    QString userDictionaryPath;
    QString userDictionaryCsvPath;
    QString systemDictionaryBuildFolder;
//    QChar setDictionary;
//    QChar setDonCsvDictionary;
};

struct SapiSetting {
    int rate = 0;
    int volume = 100;
    QString voiceName;
    int muonZan = 0;
    QString voicevox4sapiRunPath;
    int outputMode = 0;
};

struct Aqtk10Setting {
    int speed = 100;
    int step = 100;
    int high = 0;
    int accent = 100;
    int step2 = 100;
    int volume = 100;
    int voiceIndex = 0;
};

struct VoiceVoxCoreSetting {
    QString corePath;
    QString modelJsonPath;
    int speakerId = 1;
    float volume = 1.0f;
    float speed = 1.0f;
    float pitch = 0.0f;
    float intonation = 1.0f;		// 無音時間の倍率 
    bool useGpu = false;
};

struct AiSetting {
    QString fasttextModelPath;
    QString labelDefinitionCsv;
    int threshold = 70;
    bool autoCorrection = false;
};

struct SettingValues {
    TTSNAME ttsSelector = TTSNAME::VVoxCore;
    OperationalSetting oper;
    OtherSetting other;
    MecabSetting mecab;
    SapiSetting sapi;
    Aqtk10Setting aqtk;
    VoiceVoxCoreSetting vvox;
    AiSetting ai;
};

#endif // SETTINGVALUESQT_H

#endif

