// Globals.cpp
#include "Globals.h"
#include "AppVersion.h"

const QString APP_VERSION = QStringLiteral(QTMECABON_VERSION);
const QString APP_BUILD_REVISION = QStringLiteral(QTMECABON_GIT_REVISION);

SharedQueue<MecabEntry> mecabQueue;
SharedQueue<PreVoiceVoxEntry> openjtalkQueue(32);
//SharedQueue<VoiceEntry> voiceQueue;
SharedQueue<PlaybackEntry> playbackQueue;
SharedQueue<FastTextEntry> fastTextQueue;
SharedQueue<AiAnalysisEntry> aiAnalysisQueue(200);	// 誤読検出用キュー（長文対応）
SharedQueue<AiAnalysisEntry> unknownWordQueue(200);	// 未登録語彙専用キュー（長文対応）
SharedQueue<TtsEntry> ttsQueue;
SharedQueue<DbLookupEntry> dbLookupQueue(64);   // ★ 並列DB検索キュー（drop防止のため openjtalkQueue より大きく）
SharedQueue<PlaybackLineEvent> lineQueue;			// エディターの行反転キュー（チャンク単位の反転に対応）
SharedQueue<QString> logQueue(1000);			// ログ用：最大1000行

DbResultMap g_dbResultMap;                      // ★ DB補正結果マップ

std::atomic<uint8_t> runFlags = 0;

PlaybackHistoryBuffer playbackHistory;
std::atomic<int> currentPlayingHistoryIndex = -1;
