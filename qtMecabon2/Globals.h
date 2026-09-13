// Globals.h
#pragma once

#include "SharedQueue.h"
#include "MecabEntry.h"
#include "PreVoiceVoxEntry.h"
//#include "VoiceEntry.h"
#include "PlaybackEntry.h"
#include "FastTextEntry.h"
#include "AiAnalysisEntry.h"
#include "TtsEntry.h"
#include "DbLookupEntry.h"
#include "DbResultMap.h"
#include <QMutex>
#include <QVector>
#include <atomic>

// CMakeのproject(VERSION ...)から生成される、アプリ全体共通のバージョン情報。
extern const QString APP_VERSION;
extern const QString APP_BUILD_REVISION;

// ─── 再生済み履歴（Pause中の履歴ナビ用） ───────────────────────────
struct PlaybackHistoryEntry {
    int     lineNumber   = -1;
    uint32_t chunkId      = 0;  // ★ g_chunkSeq採番。同一lineNumberを共有する複数チャンクを
                                 // 一意に識別するために使う（同一文字列が同一行内に複数回
                                 // 出現する場合の反転先誤り対策で、生成順=原文出現順として利用）
    QString originalText;   // wakati分かち書き形式 "東京 は 日本 の"
    QString rawOriginalText; // 数字読み変換前の原文（誤読レポート用）
    QString mecabKana;
    QString mecabBaseForm;
    QString voicevoxKana;
    bool isValid() const { return lineNumber >= 0; }
};

class PlaybackHistoryBuffer {
public:
    void push(const PlaybackHistoryEntry& e) {
        QMutexLocker lk(&mutex_);
        buf_.append(e);
        if (buf_.size() > 100) buf_.removeFirst();
        currentIndex_ = buf_.size() - 1;
    }
    // delta: -1=前, +1=次。移動できたらtrue
    bool navigate(int delta) {
        QMutexLocker lk(&mutex_);
        int next = currentIndex_ + delta;
        if (next < 0 || next >= buf_.size()) return false;
        currentIndex_ = next;
        return true;
    }
    PlaybackHistoryEntry current() const {
        QMutexLocker lk(&mutex_);
        if (buf_.isEmpty() || currentIndex_ < 0) return {};
        return buf_[currentIndex_];
    }
    // 現在エントリと同じ lineNumber の全チャンクを結合して返す（長文対応）
    PlaybackHistoryEntry currentLine() const {
        QMutexLocker lk(&mutex_);
        if (buf_.isEmpty() || currentIndex_ < 0) return {};
        const int lineNo = buf_[currentIndex_].lineNumber;
        // 同一 lineNumber のチャンクを前後に拡張して収集
        int first = currentIndex_, last = currentIndex_;
        while (first > 0 && buf_[first - 1].lineNumber == lineNo) --first;
        while (last + 1 < buf_.size() && buf_[last + 1].lineNumber == lineNo) ++last;
        if (first == last) return buf_[currentIndex_];
        // 結合: originalText/mecabKana/mecabBaseForm はスペース区切りで連結
        PlaybackHistoryEntry merged = buf_[first];
        for (int i = first + 1; i <= last; ++i) {
            const auto& e = buf_[i];
            if (!merged.originalText.isEmpty() && !e.originalText.isEmpty())
                merged.originalText  += ' ' + e.originalText;
            else if (!e.originalText.isEmpty())
                merged.originalText   = e.originalText;
            if (!merged.rawOriginalText.isEmpty() && !e.rawOriginalText.isEmpty())
                merged.rawOriginalText += ' ' + e.rawOriginalText;
            else if (!e.rawOriginalText.isEmpty())
                merged.rawOriginalText  = e.rawOriginalText;
            if (!merged.mecabKana.isEmpty() && !e.mecabKana.isEmpty())
                merged.mecabKana     += ' ' + e.mecabKana;
            else if (!e.mecabKana.isEmpty())
                merged.mecabKana      = e.mecabKana;
            if (!merged.mecabBaseForm.isEmpty() && !e.mecabBaseForm.isEmpty())
                merged.mecabBaseForm += ' ' + e.mecabBaseForm;
            else if (!e.mecabBaseForm.isEmpty())
                merged.mecabBaseForm  = e.mecabBaseForm;
            if (!e.voicevoxKana.isEmpty())
                merged.voicevoxKana  += e.voicevoxKana;
        }
        return merged;
    }
    // 現在の直前の1チャンクのみを返す（誤読レポート機能用：反転選択中の文の
    // 直前の文だけをピンポイントで併記する。同一lineNumber内の他チャンクや
    // 前の行全体を巻き込まない）。無ければ isValid()==false を返す
    PlaybackHistoryEntry previousEntry() const {
        QMutexLocker lk(&mutex_);
        if (buf_.isEmpty() || currentIndex_ <= 0) return {};
        return buf_[currentIndex_ - 1];
    }
    // 現在の直後の1チャンクのみを返す（誤読レポート機能用：誤読語彙が反転部分の
    // 末尾付近にある場合、原因が次の文との接続にあるケースがあるため）。
    // Pause直後などまだ次のチャンクが再生履歴に記録されていない場合は
    // isValid()==false を返す
    PlaybackHistoryEntry nextEntry() const {
        QMutexLocker lk(&mutex_);
        if (buf_.isEmpty() || currentIndex_ < 0 || currentIndex_ + 1 >= buf_.size()) return {};
        return buf_[currentIndex_ + 1];
    }
    int currentIndex() const { QMutexLocker lk(&mutex_); return currentIndex_; }
    int size()         const { QMutexLocker lk(&mutex_); return buf_.size(); }
    void setCurrentIndex(int idx) {
        QMutexLocker lk(&mutex_);
        if (idx >= 0 && idx < buf_.size())
            currentIndex_ = idx;
    }
    // 指定lineNumberの全チャンクを配列のまま返す（マウスクリック位置特定用）。
    // 同一lineNumberが複数回再生されている場合は最後（末尾側）の出現のみを対象とする。
    QList<PlaybackHistoryEntry> chunksForLine(int lineNumber) const {
        QMutexLocker lk(&mutex_);
        QList<PlaybackHistoryEntry> result;
        int anchor = -1;
        for (int i = buf_.size() - 1; i >= 0; --i) {
            if (buf_[i].lineNumber == lineNumber) { anchor = i; break; }
        }
        if (anchor < 0) return result;
        int first = anchor, last = anchor;
        while (first > 0 && buf_[first - 1].lineNumber == lineNumber) --first;
        while (last + 1 < buf_.size() && buf_[last + 1].lineNumber == lineNumber) ++last;
        for (int i = first; i <= last; ++i) result << buf_[i];
        return result;
    }
    // chunksForLine()が返す配列の先頭が buf_ 上で何番目のindexかを返す（-1: 見つからず）。
    // クリック時にhistoryのcurrentIndex_をヒットしたチャンクへ同期するために使う。
    int firstIndexForLine(int lineNumber) const {
        QMutexLocker lk(&mutex_);
        int anchor = -1;
        for (int i = buf_.size() - 1; i >= 0; --i) {
            if (buf_[i].lineNumber == lineNumber) { anchor = i; break; }
        }
        if (anchor < 0) return -1;
        int first = anchor;
        while (first > 0 && buf_[first - 1].lineNumber == lineNumber) --first;
        return first;
    }
    // 指定lineNumberに対応する最後（末尾側）のチャンクindexを逆引きする。
    // Pause時、実際の反転表示(cursorLine)に合わせてhistoryカーソルを合わせるために使う
    // （合成先読み分の最新pushではなく、画面に見えている行を基準にするため）。
    // 見つからなければ-1。
    int findIndexForLine(int lineNumber) const {
        QMutexLocker lk(&mutex_);
        for (int i = buf_.size() - 1; i >= 0; --i) {
            if (buf_[i].lineNumber == lineNumber) return i;
        }
        return -1;
    }
    void clear() {
        QMutexLocker lk(&mutex_);
        buf_.clear();
        currentIndex_ = -1;
    }
    // buf_[index]と同一originalTextを持つ、より新しい（indexより後ろ＝再生が新しい）
    // エントリの個数を返す。同じ文（「はい」等）が別の行で何度も再生されている場合、
    // InfoWindow側ログにも同じ「【読み】xxx」ヘッダーが複数回出力されるため、
    // scrollToReadingBlock()が常に末尾（最新）の出現に飛んでしまい、実際にTextCanvas側で
    // 反転表示している出現（＝indexが指す出現）とズレる問題があった。この関数で
    // 「末尾から何個スキップすればindexの出現に対応するログブロックに辿り着けるか」を求める。
    int newerDuplicateCount(int index) const {
        QMutexLocker lk(&mutex_);
        if (index < 0 || index >= buf_.size()) return 0;
        const QString& text = buf_[index].originalText;
        if (text.isEmpty()) return 0;
        int count = 0;
        for (int i = index + 1; i < buf_.size(); ++i) {
            if (buf_[i].originalText == text) ++count;
        }
        return count;
    }
private:
    mutable QMutex mutex_;
    QVector<PlaybackHistoryEntry> buf_;
    int currentIndex_ = -1;
};

// 再生開始タイミングでエディター反転表示に渡す1チャンク（≒1文）分の情報。
// lineNumberだけでは同一行に複数チャンクがある場合に行全体を反転してしまうため、
// selectByOriginalText()にそのまま渡せるoriginalText/rawOriginalTextも一緒に運ぶ。
// chunkIdはhistorySearchOffsetForChunk()に渡し、同一行内に同じ文字列が複数回
// 出現する場合でも正しい出現位置（前のチャンクより後ろ）を反転できるようにする。
struct PlaybackLineEvent {
    int      lineNumber = -1;
    QString  originalText;
    QString  rawOriginalText;
    uint32_t chunkId = 0;
};

extern PlaybackHistoryBuffer playbackHistory;
extern std::atomic<int> currentPlayingHistoryIndex;  // PlaybackThreadが再生中のhistoryIndex

extern SharedQueue<MecabEntry> mecabQueue;
extern SharedQueue<PreVoiceVoxEntry> openjtalkQueue;
//extern SharedQueue<VoiceEntry> voiceQueue;
extern SharedQueue<PlaybackEntry> playbackQueue;
extern SharedQueue<FastTextEntry> fastTextQueue;
extern SharedQueue<AiAnalysisEntry> aiAnalysisQueue;
extern SharedQueue<AiAnalysisEntry> unknownWordQueue;	// ★ 追加：未登録語彙専用キュー
extern SharedQueue<TtsEntry> ttsQueue;
extern SharedQueue<DbLookupEntry> dbLookupQueue;        // ★ 並列DB検索キュー
extern SharedQueue<PlaybackLineEvent> lineQueue;		// エディターの行反転キュー（チャンク単位の反転に対応）
extern SharedQueue<QString> logQueue;					// ログ用：最大1000行

inline std::atomic_bool g_dictBuildInProgress = false;
inline std::atomic<uint32_t> g_chunkSeq{0};            // ★ チャンク採番カウンタ

// TextCanvasがMeCabへの行送り(feed)を最後まで終えた（もう新規行は来ない）ことを示すフラグ。
// startFeedToMecab()でfalseにリセットし、onMecabFeedRequested()が末尾まで送り終えた時にtrueにする。
// 全文終端の自動Stop検知（TtsSynthesisThread）で使用。
inline std::atomic_bool g_feedExhausted = false;

// パイプライン各段（Mecab/VoiceVox/FastText/Synth）が「キューから取り出した後、
// 次の段にpushし終えるまでの処理中」であることを示すカウンタ。
// 全文終端の自動Stop判定は「全キューが空」だけでは不十分（キュー間で処理中＝
// どのキューにも入っていない状態のエントリを見逃すレースがある）ため、
// 各スレッドのループ内でPipelineBusyGuardを使ってこのカウンタを保持する。
inline std::atomic<int> g_pipelineBusyCount{0};

struct PipelineBusyGuard {
    PipelineBusyGuard()  { g_pipelineBusyCount.fetch_add(1, std::memory_order_relaxed); }
    ~PipelineBusyGuard() { g_pipelineBusyCount.fetch_sub(1, std::memory_order_relaxed); }
};

// スレッド稼働ビット管理
enum ThreadBit : uint8_t {
    Thread_Mecab     = 1 << 0,
    Thread_VoiceVox  = 1 << 1,
    Thread_FastText  = 1 << 2,
    Thread_Synth     = 1 << 3,
    Thread_Playback  = 1 << 4,
    Thread_AiAnalysis= 1 << 5  // 解析スレッドがあるなら
};

extern std::atomic<uint8_t> runFlags;

// ─── ウィンドウをスクリーン内に収める ───────────────────────────────────
// restoreGeometry() の直後に呼ぶ。
// 接続が切れたモニターに保存されていた場合、プライマリスクリーンへフォールバック。
#include <QSet>
#include <QString>

// juman_correct.txt から文脈依存語彙セットを返す（遅延ロード、スレッドセーフ初期化）
// MecabParserThread のチャンク延長判定でも使用
const QSet<QString>& jumanCorrectSet();

#include <QWidget>
#include <QGuiApplication>
#include <QScreen>

inline void ensureOnScreen(QWidget* w) {
    QRect wRect = w->frameGeometry();
    for (QScreen* screen : QGuiApplication::screens()) {
        // タイトルバー30px分だけでも見えていればOK
        QRect titleBar(wRect.left(), wRect.top(), wRect.width(), 30);
        if (screen->availableGeometry().intersects(titleBar))
            return;
    }
    // どのスクリーンにも収まっていない → プライマリへ移動
    QScreen* primary = QGuiApplication::primaryScreen();
    if (primary)
        w->move(primary->availableGeometry().topLeft() + QPoint(50, 50));
}

// ─── QMenu::exec()を安全に実行する（画面外表示による固着の予防） ───────────
// QMenu::exec()はネストしたネイティブメッセージループに入るため、globalPosが
// 対象スクリーンの範囲外だとメニューが誰にも操作できない位置に表示され、
// 以後マウス/キーボードを受け付けないまま応答なしに見えることがある
// （2026-08-04、InfoWindowの右クリックメニューで実際に発生）。
// 1) 表示位置を対象スクリーンのavailableGeometry内にクランプ
// 2) 万一それでも固着した場合の保険として、一定時間操作がなければ
//    自動でメニューを閉じるウォッチドッグを仕込む（hide()はQMenu::exec()の
//    内部イベントループをaboutToHide()経由で正しく終了させる）
#include <QMenu>
#include <QTimer>
#include <QPointer>

inline void execMenuSafely(QMenu* menu, const QPoint& globalPos, int watchdogMs = 60000) {
    QRect avail;
    if (QScreen* screen = QGuiApplication::screenAt(globalPos))
        avail = screen->availableGeometry();
    else if (QScreen* primary = QGuiApplication::primaryScreen())
        avail = primary->availableGeometry();

    QPoint pos = globalPos;
    if (!avail.isNull()) {
        const QSize hint = menu->sizeHint();
        if (pos.x() + hint.width()  > avail.right())  pos.setX(avail.right()  - hint.width());
        if (pos.y() + hint.height() > avail.bottom()) pos.setY(avail.bottom() - hint.height());
        if (pos.x() < avail.left()) pos.setX(avail.left());
        if (pos.y() < avail.top())  pos.setY(avail.top());
    }

    QPointer<QMenu> guard(menu);
    QTimer::singleShot(watchdogMs, menu, [guard]() {
        if (guard) guard->hide();  // exec()のネストループをaboutToHide()経由で抜けさせる
    });

    menu->exec(pos);
}

