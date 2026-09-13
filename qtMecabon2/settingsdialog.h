#if 1

#ifndef SETTINGSDIALOG_H
#define SETTINGSDIALOG_H

// SettingsDialog.h
// qtMeCabon 設定ダイアログの GUI 構成（ヘッダファイル）
#pragma once

#include <QDialog>

class QTabWidget;
class QVBoxLayout;
class QFormLayout;
class QComboBox;
class QLineEdit;
class QCheckBox;
class QDial;
class QPushButton;
class QLabel;
class QSpinBox;
class QListWidget;
class QTableWidget;
class ClickSafeDial;

class SettingsDialog : public QDialog
{
public:
    explicit SettingsDialog(QWidget* parent = nullptr);

private:
    QWidget* createMecabTab();
    QWidget* createSapiTab();
    QWidget* createAqt10Tab();
    QWidget* createVoiceVoxTab();
    QWidget* createDictTab();         // 辞書パス設定タブ
    QWidget* createOtherTab();
    QWidget* createFastTextTab();     // fasttext用設定タブ
    QWidget* createLlamaTab();        // llama.cpp用設定タブ
    QWidget* createTeikeibunTab();    // 定型文用設定タブ
    QWidget* createClaudeApiTab();    // Claude API設定タブ
    QWidget* createMorphologyTestTab(); // 外部形態素解析プログラムの比較テスト

    void accept() override;
	bool eventFilter(QObject* obj, QEvent* event) override;

    void onTtsSelectionChanged(const QString& selected);
    void addSymbolReadingRow(const QString& symbol, const QString& reading);
    void onDialValueChangedspeedDial(int value);
    void onDialValueChangedpitchDial(int value);
    void onDialValueChangedvolumeDial(int value);
    void onDialValueChangedpauseDial(int value);
    int makeVoiceListAdd(QComboBox* p_VoiceSel, const QString& entry);
    int makeVoiceList(QComboBox* p_VoiceSel);
    void VoicevoxmodelListRead(QComboBox* p_VoiceSel, const QString& vvmDirPath = QString());

    QTabWidget* tabWidget = nullptr;

    int sapiTabIndex;
    int voicevoxTabIndex;
    int fasttextTabIndex;
    int llamaTabIndex;

    int beforeSpeed;
    int beforePitch;
    int beforeVolume;
    int beforePause;
    int beforeSapiRate = 0;
    int beforeSapiVolume = 0;

    QComboBox* ttsSelCombo = nullptr;

    // Mecab
    QLineEdit* mecabPathEdit = nullptr;
    QLineEdit* systemDicEdit = nullptr;
    QLineEdit* userDicFullEdit = nullptr;
    QLineEdit* userDicCsvEdit = nullptr;
    QLineEdit* systemDicBuildEdit = nullptr;
    QLineEdit* neologdCsvDirEdit = nullptr;
    QLineEdit* novelSaveFolderEdit = nullptr;
    QLineEdit* aiVocabularyNovelFolderEdit = nullptr;

    // Other
    QLineEdit* openJtalkDictEdit = nullptr;
    QLineEdit* openJtalkDictBuildEdit = nullptr;
    QLineEdit* infoLinesEdit = nullptr;
    QLineEdit* tempDirEdit = nullptr;
    QLineEdit* editorEdit = nullptr;
    QLineEdit* TagjumpEdit = nullptr;
    // 辞書パス設定
    QLineEdit* kojienExeEdit = nullptr;
    QLineEdit* kojienDataEdit = nullptr;
    QLineEdit* jmdictDbEdit = nullptr;
    QCheckBox* jmdictEnabledCheck = nullptr;
    QLineEdit* aozoraDbEdit = nullptr;
    QCheckBox* aozoraEnabledCheck = nullptr;
    QLineEdit* jumanExeEdit = nullptr;
    QLineEdit* jumanOptionsEdit = nullptr;
    QCheckBox* jumanEnabledCheck = nullptr;
    QCheckBox* BackColorCheck = nullptr;
    QCheckBox* displayPauseCheck = nullptr;
    QTableWidget* symbolReadingTableWidget = nullptr;
    QCheckBox* showReadingLogCheck = nullptr;
    QCheckBox* misreadPostProcessingCheck = nullptr;
    QCheckBox* misreadAutoCollectionCheck = nullptr;

    // 形態素解析テスト タブ用
    QCheckBox* morphologyTestEnabledCheck = nullptr;
    QLineEdit* morphologyTestExeEdit = nullptr;
    QLineEdit* morphologyTestOptionsEdit = nullptr;
    QSpinBox* morphologyTestTimeoutSpin = nullptr;

    // VoiceVox
    QLabel* speedLabel = nullptr;
    QLabel* pitchLabel = nullptr;
    QLabel* volumeLabel = nullptr;
    QLabel* pauseLabel = nullptr;
    ClickSafeDial* speedDial = nullptr;
    ClickSafeDial* pitchDial = nullptr;
    ClickSafeDial* volumeDial = nullptr;
    ClickSafeDial* pauseDial = nullptr;
    QComboBox* speakerCombo = nullptr;
    QCheckBox* useGpuCheck = nullptr;
    QLineEdit* vvmPathEdit = nullptr;

    // SAPI
    QLineEdit* sapiRunPathEdit = nullptr;
    QComboBox* sapiOutputModeCombo = nullptr;
    QComboBox* sapiVoiceCombo = nullptr;
    QSpinBox* sapiSilentRemainSpin = nullptr;

    QComboBox* csvCharsetCombo = nullptr;

    // fastText タブ用
    QLineEdit* fasttextModelPathEdit = nullptr;
    QLineEdit* fasttextLabelCsvEdit = nullptr;
    QSpinBox* fasttextThresholdSpin = nullptr;
    QCheckBox* fasttextAutoCorrectionCheck = nullptr;

    // llama.cpp タブ用
    QLineEdit* llamaExePathEdit = nullptr;
    QLineEdit* llamaModelPathEdit = nullptr;
    QSpinBox* llamaContextSpin = nullptr;
    QSpinBox* llamaPredictSpin = nullptr;
    QLineEdit* llamaTemperatureEdit = nullptr;
    QCheckBox* llamaEnabledCheck = nullptr;
    QLabel* llamaHintLabel = nullptr;  // メモリ不足時のヒント表示

    // 定型文タブ用
    QCheckBox*   teikeibunEnabledCheck    = nullptr;
    QListWidget* teikeibunPhraseList      = nullptr;
    QLineEdit*   teikeibunBellWavEdit     = nullptr;
    QSpinBox*    teikeibunBellVolumeSpin  = nullptr;
    QSpinBox*    teikeibunBellFadeInSpin  = nullptr;
    QSpinBox*    teikeibunPhraseVolumeSpin = nullptr;
    QComboBox*   teikeibunAudioDeviceCombo = nullptr;

    // Claude API タブ用
    QCheckBox* claudeApiEnabledCheck = nullptr;
    QLineEdit* claudeApiKeyEdit      = nullptr;
    QLineEdit* claudeApiModelEdit    = nullptr;
    QLabel*    claudeApiCostLabel    = nullptr;  // 累計課金額表示（Anthropic API）
};

#endif // SETTINGSDIALOG_H

#else

#ifndef SETTINGSDIALOG_H
#define SETTINGSDIALOG_H

// SettingsDialog.h
// qtMeCabon 設定ダイアログの GUI 構成（ヘッダファイル）
#pragma once

#include <QDialog>

class QTabWidget;
class QVBoxLayout;
class QFormLayout;
class QComboBox;
class QLineEdit;
class QCheckBox;
class QDial;
class QPushButton;
class QLabel;
class QSpinBox;
class ClickSafeDial;


class SettingsDialog : public QDialog
{
public:
    explicit SettingsDialog(QWidget* parent = nullptr);

private:
    QWidget* createMecabTab();
    QWidget* createSapiTab();
    QWidget* createAqt10Tab();
    QWidget* createVoiceVoxTab();
    QWidget* createOtherTab();
	void accept();
	void onTtsSelectionChanged(const QString& selected);
	void bindDialToProfile(QDial* dial, float& target, /*int& dialSaveValue, */float min, float max);
	void onDialValueChangedspeedDial(int value);
	void onDialValueChangedpitchDial(int value);
	void onDialValueChangedvolumeDial(int value);
	void onDialValueChangedpauseDial(int value);
	int makeVoiceListAdd(QComboBox *p_VoiceSel, const QString &entry);
	int makeVoiceList(QComboBox *p_VoiceSel);
	void VoicevoxmodelListRead(QComboBox *p_VoiceSel);


    QTabWidget* tabWidget = NULL;

	int sapiTabIndex;
	int voicevoxTabIndex;
    int beforeSpeed;
    int beforePitch;
    int beforeVolume;
    int beforePause;
    int beforeSapiRate = 0;
    int beforeSapiVolume = 0;

    QComboBox* ttsSelCombo = NULL;

    QLineEdit* mecabPathEdit = NULL;
	QLineEdit* systemDicEdit = NULL;
	QLineEdit* userDicFullEdit = NULL;
	QLineEdit* userDicCsvEdit = NULL;
	QLineEdit* systemDicBuildEdit = NULL;

    QLineEdit* openJtalkDictEdit = NULL;
    QLineEdit* openJtalkDictBuildEdit = NULL;

	QLineEdit* infoLinesEdit = NULL;
	QLineEdit* tempDirEdit = NULL;
	QLineEdit* editorEdit = NULL;
	QLineEdit* TagjumpEdit = NULL;
    QCheckBox* BackColorCheck = NULL;
    QCheckBox* displayPauseCheck = NULL;
    QCheckBox* symbolSkipCheck = NULL;

    QLabel* speedLabel = NULL;
    QLabel* pitchLabel = NULL;
    QLabel* volumeLabel = NULL;
    QLabel* pauseLabel = NULL;
    ClickSafeDial* speedDial = NULL;
    ClickSafeDial* pitchDial = NULL;
    ClickSafeDial* volumeDial = NULL;
    ClickSafeDial* pauseDial = NULL;
    QComboBox* speakerCombo = NULL;
    QCheckBox* useGpuCheck = NULL;
    QLineEdit* sapiRunPathEdit = NULL;
    QComboBox* sapiOutputModeCombo = NULL;
    QComboBox* sapiVoiceCombo = NULL;
    QSpinBox* sapiSilentRemainSpin = NULL;

	QComboBox* csvCharsetCombo;
	
	
};

#endif // SETTINGSDIALOG_H
#endif
