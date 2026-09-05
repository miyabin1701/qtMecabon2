#pragma once

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVector>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QFrame>
#include <QButtonGroup>
#include <QJsonObject>
#include <QJsonArray>

// アクセント型補正ダイアログ
//
// 使用方法:
//   AccentCorrectionDialog dlg(selectedText, parent);
//   dlg.exec();
//
// 1. 選択テキストを VoiceVox audio_query で解析
// 2. 上段でトークン(アクセント句)を選択
// 3. 下段でアクセント型ボタンをクリック → 即試聴
// 4. 「登録」で addWord.csv に保存

class AccentCorrectionDialog : public QDialog {
    Q_OBJECT
public:
    explicit AccentCorrectionDialog(const QString& selectedText,
                                    QWidget* parent = nullptr);

private slots:
    void onTokenSelected(int phraseIndex);
    void onAccentButtonClicked(int accentType);
    void onRegisterClicked();

private:
    // ----- ユーティリティ -----
    // カタカナをモーラ単位に分割 (拗音は前のモーラに付属)
    static QStringList splitMorae(const QString& kana);
    // 読みから発音へ変換 (オウ/ウウ → オー/ウー)
    static QString toHatsuon(const QString& kana);
    // モーラ index が高音かどうか (accentType に基づく)
    static bool isHighMora(int idx, int accentType, int moraCount);
    // 高低パターン文字列 (例: 型2/4 → "低高低低")
    static QString makePatternStr(int accentType, int moraCount);

    // VoiceVox audio_query でテキスト解析、accent_phrases を取り出す
    // 成功したら true を返し audioQueryJson_ に結果を格納
    bool analyzeWithVoiceVox(const QString& text);

    // 上段トークンボタン群を構築/更新
    void buildTokenButtons();
    // 下段アクセント型ボタン群を構築/更新
    void buildAccentButtons(int phraseIndex);

    // 選択中フレーズ単体のテキスト/読みで合成して再生
    QByteArray synthesizePhrase(int phraseIndex, int accentType);

    // addWord.csv に保存
    bool saveToAddWordCsv(int phraseIndex, int accentType);

    // ----- データ -----
    QString  selectedText_;           // 元の選択テキスト
    QJsonObject audioQueryJson_;      // VoiceVox audio_query 結果
    QJsonArray  accentPhrases_;       // accent_phrases 配列

    int selectedPhraseIdx_ = -1;      // 現在選択中のトークン index
    int selectedAccentType_ = 0;

    // ----- UI -----
    QWidget*     tokenArea_    = nullptr;  // 上段: トークンボタン群のコンテナ
    QHBoxLayout* tokenLayout_  = nullptr;
    QWidget*     accentArea_   = nullptr;  // 下段: アクセント型ボタン群のコンテナ
    QHBoxLayout* accentLayout_ = nullptr;
    QLabel*      statusLabel_  = nullptr;
    QLabel*      selectedInfo_ = nullptr;  // 選択中トークン情報
    QPushButton* registerBtn_  = nullptr;

    QButtonGroup* tokenBtnGroup_  = nullptr;
    QButtonGroup* accentBtnGroup_ = nullptr;
};
