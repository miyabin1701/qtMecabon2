// DbLookupThread.cpp
#include "DbLookupThread.h"
#include "Globals.h"
#include "PipelineWaitTrace.h"
#include "DbResultMap.h"
#include "VocabularyDb.h"
#include "ContextReadingDb.h"
#include "KanaConverter.h"
#include "PlayState.h"
#include "profilemanager.h"
#include "BertHomographPredictor.h"
#include <QRegularExpression>
#include <QSet>
#include <QDebug>
#include <windows.h>

static bool containsKanjiDbl(const QString& s) {
    static const QRegularExpression re(R"([一-龯々〆ヵヶ])");
    return re.match(s).hasMatch();
}

// 「ような」（よう:posid65 + な:posid25,base=だ）2トークンのクッション表現かどうか判定。
// naIdx が「な」側を指しているときに true を返す（例：「陰陽師のような印」で
// 「印」から見た文脈リンクの参照範囲が「ような」に消費されてしまい、本来重要な
// 語（陰陽師等）まで届かない問題への対処。この2トークンだけを数えずに読み飛ばす）
static bool isYouNaCushion(const QStringList& surfaces, const QVector<QString>& bases,
                            const QVector<unsigned short>& posids, int naIdx) {
    if (naIdx < 1 || naIdx >= surfaces.size()) return false;
    if (surfaces[naIdx] != QStringLiteral("な")) return false;
    if (naIdx < posids.size() && posids[naIdx] != 25) return false;
    if (naIdx < bases.size() && bases[naIdx] != QStringLiteral("だ")) return false;
    int youIdx = naIdx - 1;
    if (surfaces[youIdx] != QStringLiteral("よう")) return false;
    if (youIdx < posids.size() && posids[youIdx] != 65) return false;
    return true;
}

DbLookupThread::DbLookupThread(QObject* parent) : QThread(parent) {}

void DbLookupThread::run()
{
    ready_.store(false, std::memory_order_release);
    // このスレッドはトークン（漢字含む語）ごとにContextReadingDb/VocabularyDbへ
    // 小さなSELECTを大量に発行する（DiskI/O多発の主因）。読み上げ中の常時HDDアクセスが
    // 他プロセスの動作に影響するとのユーザー報告を受け、Windowsの
    // THREAD_MODE_BACKGROUND_BEGIN（Vista以降の公式API）でこのスレッド単体のみ
    // CPU優先度とI/O優先度を下げる。プロセス全体やTTS再生スレッド（音切れ回避のため
    // 優先度を落とせない）には影響しない。
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    VocabularyDb    vocabDb(ProfileManager::vocabDbPath());
    ContextReadingDb ctxDb(ProfileManager::contextReadingDbPath());
    ctxDb.createTables();
    // BERT同形異音語判定(側/人/長/角/方/様/間/者/中/行っ等、dbStatic/bert/参照)。
    // プロセス内で初回のみロード(442MBのONNXモデルを再生開始のたびに読み直さないため)。
    // モデル未配置/ロード失敗時はnullptrが返り、以降は従来通りContextReadingDb等のみで動作する。
    BertHomographPredictor* bertPredictor = getBertHomographPredictor(ProfileManager::bertModelDir());
    // キューの初期化は再生開始・停止を管理する側で行う。
    // ここでBERT初回ロード後にclearすると、そのロード中にMeCab側が積んだ
    // 開始直後のチャンクを消し、文脈DB補正が欠落する。
    ready_.store(true, std::memory_order_release);

    PipelineWaitTrace inputWait("DbLookup", "dbLookupQueue-empty");
    while (true) {
        DbLookupEntry entry;
        if (!dbLookupQueue.tryPop(entry, 100)) {
			inputWait.setWaiting(true);
            auto s = PlayStateManager::instance().getPlayState();
            if (s == PlayState::Stop || s == PlayState::PreStop) {
                dbLookupQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		inputWait.setWaiting(false);
        if (!entry.isValid()) continue;
        PipelineBusyGuard busyGuard;  // 処理中を表明（全文終端の自動Stop誤判定防止）

        const QStringList surfaces = entry.originalText.split(u' ');
        const int n = surfaces.size();
        // baseSurfaces が空なら surfaces をそのまま使う
        const QVector<QString>& bases = entry.baseSurfaces.isEmpty()
            ? QVector<QString>(surfaces.begin(), surfaces.end())
            : entry.baseSurfaces;

        // --- BERT同形異音語判定: チャンク内にBERT登録済み表記が1つでもあれば
        //     このチャンク全体で1回だけ推論(表記ごとに繰り返さない)。
        //     結果は出現順のリストとして持ち、下のループでsurfaces[i]がBERT登録済みの
        //     たびに先頭から1件ずつ消費する(bertResultIdxで管理)。
        QVector<BertPrediction> bertResults;
        if (bertPredictor && bertPredictor->hasAnyRegistered(surfaces)) {
            bertResults = bertPredictor->predict(surfaces);
        }
        int bertResultIdx = 0;

        for (int i = 0; i < n; ++i) {
            const QString& surface = surfaces[i];
            if (!containsKanjiDbl(surface)) continue;

            // 「謁見の間」「応接の間」等の部屋名はマ固定。
            // BERT/ContextReadingDbのどちらよりも先に適用し、表層列と基本形列の
            // どちらで渡されても判定できるようにする。
            // チャンク先頭でも前置語を失わない。特に「討滅せし｜者」のような
            // 境界では、同一チャンク内だけを見ると者=シャ保護が先に成立して
            // ContextReadingDbへ到達できず、モノへ戻せなかった。
            const auto prevSurfaceAt = [&](int distance) -> QString {
                const int idx = i - distance;
                if (idx >= 0)
                    return surfaces.value(idx);
                const int tailIdx = -idx - 1; // i=0,distance=1 -> 境界直前[0]
                return entry.prevChunkTailSurfaces.value(tailIdx);
            };
            const auto prevBaseAt = [&](int distance) -> QString {
                const int idx = i - distance;
                if (idx >= 0)
                    return bases.value(idx);
                // 境界越しには基本形列がないので、表層を同等の判定材料として使う。
                const int tailIdx = -idx - 1;
                return entry.prevChunkTailSurfaces.value(tailIdx);
            };
            const QString prev1 = prevSurfaceAt(1);
            const QString prev2 = prevSurfaceAt(2);
            const QString prev3 = prevSurfaceAt(3);
            const QString basePrev1 = prevBaseAt(1);
            const QString basePrev2 = prevBaseAt(2);

            // 「目撃 者」「容疑 者」など、MeCabが接尾的な「者=シャ」を既に
            // 正しく選んでいる場合は、BERT/文脈DB/語彙DBで「モノ」へ逆補正しない。
            // 元読みがモノの「何者」等には適用しないので、同形異音の余地は残る。
            const QString originalReading = i < entry.mecabReadings.size()
                ? KanaConverter::hiraganaToKatakana(entry.mecabReadings[i]) : QString();
            const int currentPosid = i < entry.mecabPosid.size()
                ? static_cast<int>(entry.mecabPosid[i]) : -1;
            // posidは辞書・分割経路によって接尾辞扱いにならない場合があるため、
            // MeCabが選んだ元読みそのものを基準にする。「その者」等で元読みが
            // モノなら保護されず、目撃者・従事者等のシャだけが保護される。
            // MeCabは一部の「～者」を機械的にシャへ寄せる。実例で誤読を確認した
            // 語だけはモノを優先し、それ以外の目撃者・従事者等は従来どおり守る。
            static const QSet<QString> monoPersonPrev = {
                QStringLiteral("強き"), QStringLiteral("よそ"),
                QStringLiteral("人気"), QStringLiteral("親不孝"),
                QStringLiteral("若"), QStringLiteral("働き"),
                QStringLiteral("卑怯"), QStringLiteral("曲"),
                QStringLiteral("愚か"), QStringLiteral("怠け"),
                QStringLiteral("馬鹿"), QStringLiteral("ばか"),
                QStringLiteral("変わり"), QStringLiteral("変り"),
                QStringLiteral("嫌われ"), QStringLiteral("流れ"),
                QStringLiteral("荒くれ"), QStringLiteral("ならず"),
                QStringLiteral("小心"), QStringLiteral("臆病"),
                QStringLiteral("正直"), QStringLiteral("不器用"),
                // 古典的連体形「～せし者／～し者」は行為をした人を指すモノ。
                // 誤読例: 討滅せし者、討伐せし者、選ばれし者。
                QStringLiteral("せし"), QStringLiteral("し")
            };
            const bool forceMonoPerson = surface == QStringLiteral("者")
                && (monoPersonPrev.contains(prev1) || monoPersonPrev.contains(basePrev1));
            if (forceMonoPerson) {
                g_dbResultMap.insert(entry.chunkId, i, QStringLiteral("モノ"));
                qDebug() << "[DbLookupThread] force 者=モノ:" << prev1 << surface;
                if (bertPredictor && bertPredictor->isRegistered(surface)
                    && bertResultIdx < bertResults.size()
                    && bertResults[bertResultIdx].surface == surface)
                    ++bertResultIdx;
                continue;
            }
            const bool preserveShaSuffix = surface == QStringLiteral("者")
                && originalReading == QStringLiteral("シャ");
            // 週＋間など、辞書が接尾語として解析したカンだけを保護する。
            // 長い間=アイダや間を置く=マは接尾語ではないため対象外。
            const bool preserveKanSuffix = surface == QStringLiteral("間")
                && (currentPosid == 51 || currentPosid == 58)
                && originalReading == QStringLiteral("カン");
            // 敬称の「殿=ドノ」を、文脈非依存の既定値「シンガリ」で逆補正しない。
            // 最後尾を表す用法はMeCab自身がシンガリを選ぶため、その場合は保護しない。
            const bool preserveDonoHonorific = surface == QStringLiteral("殿")
                && originalReading == QStringLiteral("ドノ");
            // 「空がある／空が広がる」等で、MeCabが天を表すソラを正しく選んで
            // いる場合は、BERTのカラ判定で逆補正しない。「箱を空にする」等は
            // 次助詞が「が」ではなく、MeCab元読みも通常カラなので対象外。
            const QString next1 = i + 1 < n ? surfaces.value(i + 1) : QString();
            const QString baseNext1 = i + 1 < bases.size() ? bases.value(i + 1) : QString();
            const QString next2 = i + 2 < n ? surfaces.value(i + 2) : QString();
            const QString baseNext2 = i + 2 < bases.size() ? bases.value(i + 2) : QString();
            const QString next3 = i + 3 < n ? surfaces.value(i + 3) : QString();

            // 確認済み誤読レポートのうち、表層と隣接条件だけで読みが一意になるもの。
            // BERT/文脈DBより先に限定適用し、同形異音の一般用法へ波及させない。
            const bool prevIsNumber = i > 0 && i - 1 < entry.mecabPosid.size()
                && entry.mecabPosid[i - 1] == 48;
            // JMdictで「代名詞等＋等」の末尾がラになることを確認した語だけ。
            // 一等・上等・高等・同等等のトウ読みには波及させない。
            static const QSet<QString> raPronounPrefixes = {
                QStringLiteral("我"), QStringLiteral("吾"), QStringLiteral("俺"),
                QStringLiteral("僕"), QStringLiteral("儂"), QStringLiteral("君"),
                QStringLiteral("奴"), QStringLiteral("彼"), QStringLiteral("彼女"),
                QStringLiteral("彼奴"), QStringLiteral("御前"), QStringLiteral("汝"),
                QStringLiteral("私"), QStringLiteral("此"), QStringLiteral("これ"),
                QStringLiteral("それ"), QStringLiteral("こいつ"), QStringLiteral("そいつ"),
                QStringLiteral("あいつ"), QStringLiteral("やつ"), QStringLiteral("うち"),
                QStringLiteral("おのれ"), QStringLiteral("おまえ")
            };
            const bool isRaPronounPrefix = raPronounPrefixes.contains(prev1)
                || raPronounPrefixes.contains(basePrev1);
            QString confirmedReading;
            // 「行っ」は「行く／行う」の両方に現れるため、表層だけの既定値で
            // 決めない。格助詞と目的語・経路を先に見て、明確な用法だけ確定する。
            // 「斜め上を行く」のように「を」を取る移動用法もあるので、単純な
            // 「直前が『を』ならオコナッ」という旧DB条件には戻さない。
            static const QSet<QString> movementPathObjects = {
                QStringLiteral("道"), QStringLiteral("街道"), QStringLiteral("大通り"),
                QStringLiteral("通り"), QStringLiteral("路地"), QStringLiteral("廊下"),
                QStringLiteral("斜め上"), QStringLiteral("上"), QStringLiteral("先")
            };
            static const QSet<QString> movementFollowingActions = {
                QStringLiteral("み"), QStringLiteral("来"), QStringLiteral("帰り"),
                QStringLiteral("帰っ"), QStringLiteral("捕獲"), QStringLiteral("教え")
            };
            const bool isMovementPathObject = prev1 == QStringLiteral("を")
                && (movementPathObjects.contains(prev2) || movementPathObjects.contains(basePrev2));
            const bool isConductObject = prev1 == QStringLiteral("を") && !isMovementPathObject;
            const bool isMovementDestination = prev1 == QStringLiteral("に")
                || prev1 == QStringLiteral("へ") || prev1 == QStringLiteral("まで")
                || ((prev1 == QStringLiteral("と") || basePrev1 == QStringLiteral("と"))
                    && (prev2 == QStringLiteral("へ") || basePrev2 == QStringLiteral("へ")));
            const bool isMovementAuxiliary = prev1 == QStringLiteral("て")
                || prev1 == QStringLiteral("で");
            const bool isMovementSequence = next1 == QStringLiteral("て")
                && movementFollowingActions.contains(next2);
            if (surface == QStringLiteral("行っ")
                && (isMovementDestination || isMovementPathObject
                    || isMovementAuxiliary || (!isConductObject && isMovementSequence)))
                confirmedReading = QStringLiteral("イッ");
            else if (surface == QStringLiteral("行っ") && isConductObject)
                confirmedReading = QStringLiteral("オコナッ");
            else if (surface == QStringLiteral("強い") && next1.startsWith(QStringLiteral("られ")))
                confirmedReading = QStringLiteral("シイ");
            else if (surface == QStringLiteral("通") && prevIsNumber)
                confirmedReading = QStringLiteral("ツウ");
            else if (surface == QStringLiteral("人") && prevIsNumber)
                confirmedReading = QStringLiteral("ニン");
            else if (surface == QStringLiteral("回") && prevIsNumber)
                confirmedReading = QStringLiteral("カイ");
            else if (surface == QStringLiteral("回のみ") && prevIsNumber)
                confirmedReading = QStringLiteral("カイノミ");
            else if (surface == QStringLiteral("所")
                     && (prev1 == QStringLiteral("つっこみ") || basePrev1 == QStringLiteral("つっこみ")))
                confirmedReading = QStringLiteral("ドコロ");
            else if (surface == QStringLiteral("養鳴"))
                confirmedReading = QStringLiteral("ヨウメイ");
            else if (surface == QStringLiteral("貴女"))
                confirmedReading = QStringLiteral("アナタ");
            else if (surface == QStringLiteral("下")
                     && (next1 == QStringLiteral("僕") || baseNext1 == QStringLiteral("僕")))
                confirmedReading = QStringLiteral("ゲ");
            else if (surface == QStringLiteral("等") && isRaPronounPrefix)
                confirmedReading = QStringLiteral("ラ");
            else if (surface == QStringLiteral("等")
                     && (next1 == QStringLiteral("を") || baseNext1 == QStringLiteral("を")))
                confirmedReading = QStringLiteral("ナド");
            else if (surface == QStringLiteral("我")
                     && (next1 == QStringLiteral("等") || baseNext1 == QStringLiteral("等")))
                confirmedReading = QStringLiteral("ワレ");
            else if (surface == QStringLiteral("髪") && originalReading == QStringLiteral("ガミ")
                     && (prev1.endsWith(QStringLiteral("黒い")) || basePrev1.endsWith(QStringLiteral("黒い"))))
                confirmedReading = QStringLiteral("カミ");
            else if (surface == QStringLiteral("如く")
                     && (prev1 == QStringLiteral("が") || basePrev1 == QStringLiteral("が")))
                confirmedReading = QStringLiteral("ゴトク");
            else if (surface == QStringLiteral("罪")
                     && (prev1 == QStringLiteral("反逆") || basePrev1 == QStringLiteral("反逆")))
                confirmedReading = QStringLiteral("ザイ");
            else if (surface == QStringLiteral("貴")
                     && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方"))
                     && (next2 == QStringLiteral("の") || baseNext2 == QStringLiteral("の")))
                confirmedReading = QStringLiteral("キ");
            else if (surface == QStringLiteral("貴")
                     && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方"))
                     && (next2 == QStringLiteral("しか") || baseNext2 == QStringLiteral("しか")))
                confirmedReading = QStringLiteral("アナ");
            else if (surface == QStringLiteral("前")
                     && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方")))
                confirmedReading = QStringLiteral("ゼン");
            else if (surface == QStringLiteral("片")
                     && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方")))
                confirmedReading = QStringLiteral("カタ");
            else if (surface == QStringLiteral("一")
                     && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方")))
                confirmedReading = QStringLiteral("イッ");
            else if (surface == QStringLiteral("一")
                     && (next1 == QStringLiteral("言") || baseNext1 == QStringLiteral("言")))
                confirmedReading = QStringLiteral("ヒト");
            else if (surface == QStringLiteral("一")
                     && (next1 == QStringLiteral("端") || baseNext1 == QStringLiteral("端")))
                confirmedReading = QStringLiteral("イッ");
            else if (surface == QStringLiteral("言")
                     && (prev1 == QStringLiteral("一") || basePrev1 == QStringLiteral("一")))
                confirmedReading = QStringLiteral("コト");
            else if (surface == QStringLiteral("端")
                     && (prev1 == QStringLiteral("一") || basePrev1 == QStringLiteral("一")))
                confirmedReading = QStringLiteral("タン");
            else if (surface == QStringLiteral("豚")
                     && (next1 == QStringLiteral("頭") || baseNext1 == QStringLiteral("頭")))
                confirmedReading = QStringLiteral("トン");
            else if (surface == QStringLiteral("頭")
                     && (prev1 == QStringLiteral("豚") || basePrev1 == QStringLiteral("豚")))
                confirmedReading = QStringLiteral("トウ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("生まれ") || basePrev1 == QStringLiteral("生まれる")))
                confirmedReading = QStringLiteral("ガタ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("言い") || basePrev1 == QStringLiteral("言う")))
                confirmedReading = QStringLiteral("カタ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("貴") || basePrev1 == QStringLiteral("貴"))
                     && (next1 == QStringLiteral("の") || baseNext1 == QStringLiteral("の")))
                confirmedReading = QStringLiteral("ホウ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("貴") || basePrev1 == QStringLiteral("貴"))
                     && (next1 == QStringLiteral("しか") || baseNext1 == QStringLiteral("しか")))
                confirmedReading = QStringLiteral("タ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("前") || basePrev1 == QStringLiteral("前")))
                confirmedReading = QStringLiteral("ポウ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("片") || basePrev1 == QStringLiteral("片")))
                confirmedReading = QStringLiteral("ホウ");
            else if (surface == QStringLiteral("方")
                     && (prev1 == QStringLiteral("一") || basePrev1 == QStringLiteral("一")))
                confirmedReading = QStringLiteral("ポウ");
            // 誤読レポートの限定補正。トークンの結合・削除は行わず、
            // 完全な隣接表層が一致したスロットの読みだけを置換する。
            else if (surface == QStringLiteral("魔") && next1 == QStringLiteral("攻"))
                confirmedReading = QStringLiteral("マ");
            else if (surface == QStringLiteral("攻") && prev1 == QStringLiteral("魔"))
                confirmedReading = QStringLiteral("コウ");
            else if (surface == QStringLiteral("焼") && next1 == QStringLiteral("滅"))
                confirmedReading = QStringLiteral("ショウ");
            else if (surface == QStringLiteral("滅") && prev1 == QStringLiteral("焼"))
                confirmedReading = QStringLiteral("メツ");
            else if (surface == QStringLiteral("殺") && next1 == QStringLiteral("刀"))
                confirmedReading = QStringLiteral("サツ");
            else if (surface == QStringLiteral("刀") && prev1 == QStringLiteral("殺"))
                confirmedReading = QStringLiteral("トウ");
            else if (surface == QStringLiteral("水") && next1 == QStringLiteral("竜")
                     && next2 == QStringLiteral("族"))
                confirmedReading = QStringLiteral("スイ");
            else if (surface == QStringLiteral("竜") && prev1 == QStringLiteral("水")
                     && next1 == QStringLiteral("族"))
                confirmedReading = QStringLiteral("リュウ");
            else if (surface == QStringLiteral("一") && next1 == QStringLiteral("期")
                     && next2 == QStringLiteral("一"))
                confirmedReading = QStringLiteral("イチ");
            else if (surface == QStringLiteral("期") && prev1 == QStringLiteral("一")
                     && next1 == QStringLiteral("一") && next2 == QStringLiteral("会"))
                confirmedReading = QStringLiteral("ゴ");
            else if (surface == QStringLiteral("一") && prev1 == QStringLiteral("期")
                     && prev2 == QStringLiteral("一") && next1 == QStringLiteral("会"))
                confirmedReading = QStringLiteral("イチ");
            else if (surface == QStringLiteral("会") && prev1 == QStringLiteral("一")
                     && prev2 == QStringLiteral("期"))
                confirmedReading = QStringLiteral("エ");
            else if (surface == QStringLiteral("大事") && prev1 == QStringLiteral("かなり")
                     && next1 == QStringLiteral("に") && next2 == QStringLiteral("なっ"))
                confirmedReading = QStringLiteral("オオゴト");
            else if (surface == QStringLiteral("弾か") && prev2 == QStringLiteral("って")
                     && next1 == QStringLiteral("れ"))
                confirmedReading = QStringLiteral("ハジカ");
            else if (surface == QStringLiteral("一") && prev1 == QStringLiteral("の")
                     && next1 == QStringLiteral("声"))
                confirmedReading = QStringLiteral("ヒト");
            else if (surface == QStringLiteral("声") && prev1 == QStringLiteral("一")
                     && prev2 == QStringLiteral("の"))
                confirmedReading = QStringLiteral("コエ");
            else if (surface == QStringLiteral("我") && next1 == QStringLiteral("に")
                     && (next2 == QStringLiteral("返る") || baseNext2 == QStringLiteral("返る")))
                confirmedReading = QStringLiteral("ワレ");
            else if (surface == QStringLiteral("数") && next1 == QStringLiteral("こそ"))
                confirmedReading = QStringLiteral("カズ");
            else if (surface == QStringLiteral("正しき")
                     && originalReading == QStringLiteral("セイシキ"))
                confirmedReading = QStringLiteral("タダシキ");
            else if (surface == QStringLiteral("時")
                     && (prev1 == QStringLiteral("プレイ")
                         || prev1 == QStringLiteral("ソロプレイ")))
                confirmedReading = QStringLiteral("ジ");
            else if (surface == QStringLiteral("干物") && prev1 == QStringLiteral("の")
                     && prev2 == QStringLiteral("魚"))
                confirmedReading = QStringLiteral("ヒモノ");
            else if (surface == QStringLiteral("港町") && next1 == QStringLiteral("アクアス"))
                confirmedReading = QStringLiteral("ミナトマチ");
            else if (surface == QStringLiteral("命") && next1 == QStringLiteral("を")
                     && next2 == QStringLiteral("優先"))
                confirmedReading = QStringLiteral("イノチ");
            else if (surface == QStringLiteral("一文字") && prev1 == QStringLiteral("斬"))
                confirmedReading = QStringLiteral("イチモンジ");
            else if (surface == QStringLiteral("生") && next1 == QStringLiteral("の")
                     && next2 == QStringLiteral("食材"))
                confirmedReading = QStringLiteral("ナマ");
            else if (surface == QStringLiteral("酒") && next1 == QStringLiteral("を")
                     && next2.startsWith(QStringLiteral("くみかわし")))
                confirmedReading = QStringLiteral("サケ");
            else if (surface == QStringLiteral("側") && prev1 == QStringLiteral("が")
                     && prev2 == QStringLiteral("私") && next1 == QStringLiteral("に"))
                confirmedReading = QStringLiteral("ソバ");
            else if (surface == QStringLiteral("土") && next1 == QStringLiteral("を"))
                confirmedReading = QStringLiteral("ツチ");
            else if (surface == QStringLiteral("水分") && next1 == QStringLiteral("身")
                     && next2 == QStringLiteral("の"))
                confirmedReading = QStringLiteral("ミズブン");
            else if (surface == QStringLiteral("身") && prev1 == QStringLiteral("水分")
                     && next1 == QStringLiteral("の"))
                confirmedReading = QStringLiteral("シン");
            else if (surface == QStringLiteral("主") && prev1 == QStringLiteral("の")
                     && prev2 == QStringLiteral("近海") && next1 == QStringLiteral("を"))
                confirmedReading = QStringLiteral("ヌシ");
            else if (surface == QStringLiteral("大海") && next1 == QStringLiteral("蛇"))
                confirmedReading = QStringLiteral("オオウミ");
            else if (surface == QStringLiteral("一") && next1 == QStringLiteral("目")
                     && next2 == QStringLiteral("で"))
                confirmedReading = QStringLiteral("ヒト");
            else if (surface == QStringLiteral("目") && prev1 == QStringLiteral("一")
                     && next1 == QStringLiteral("で"))
                confirmedReading = QStringLiteral("メ");
            else if (surface == QStringLiteral("イチ") && next1 == QStringLiteral("か")
                     && next2 == QStringLiteral("月"))
                confirmedReading = QStringLiteral("イッ");
            else if (surface == QStringLiteral("月") && prev1 == QStringLiteral("か")
                     && prev2 == QStringLiteral("イチ"))
                confirmedReading = QStringLiteral("ゲツ");
            else if (surface == QStringLiteral("一") && next1 == QStringLiteral("生")
                     && next2.startsWith(QStringLiteral("過ごし")))
                confirmedReading = QStringLiteral("イッ");
            else if (surface == QStringLiteral("生") && prev1 == QStringLiteral("一")
                     && next1.startsWith(QStringLiteral("過ごし")))
                confirmedReading = QStringLiteral("ショウ");
            else if (surface == QStringLiteral("傾げ") && prev1 == QStringLiteral("を")
                     && prev2 == QStringLiteral("首"))
                confirmedReading = QStringLiteral("カシゲ");
            else if (surface == QStringLiteral("関") && next1 == QStringLiteral("門"))
                confirmedReading = QStringLiteral("カン");
            else if (surface == QStringLiteral("門") && prev1 == QStringLiteral("関"))
                confirmedReading = QStringLiteral("モン");
            else if (surface == QStringLiteral("元") && next1 == QStringLiteral("気")
                     && next2 == QStringLiteral("に"))
                confirmedReading = QStringLiteral("ゲン");
            else if (surface == QStringLiteral("気") && prev1 == QStringLiteral("元")
                     && next1 == QStringLiteral("に"))
                confirmedReading = QStringLiteral("キ");
            else if (surface == QStringLiteral("市場") && next1 == QStringLiteral("に")
                     && next2.startsWith(QStringLiteral("行き")))
                confirmedReading = QStringLiteral("イチバ");
            else if (surface == QStringLiteral("仇") && prev1 == QStringLiteral("を")
                     && prev2 == QStringLiteral("恩") && next1 == QStringLiteral("で"))
                confirmedReading = QStringLiteral("アダ");
            else if (surface == QStringLiteral("宝物") && prev1 == QStringLiteral("の")
                     && prev2 == QStringLiteral("わたし"))
                confirmedReading = QStringLiteral("タカラモノ");
            else if (surface == QStringLiteral("畳") && prevIsNumber)
                confirmedReading = QStringLiteral("ジョウ");
            else if (surface == QStringLiteral("堪え")
                     && next1.startsWith(QStringLiteral("切れ")))
                confirmedReading = QStringLiteral("コラエ");
            else if (surface == QStringLiteral("一") && next1 == QStringLiteral("月")
                     && next2 == QStringLiteral("の") && next3 == QStringLiteral("給料"))
                confirmedReading = QStringLiteral("ヒト");
            else if (surface == QStringLiteral("月") && prev1 == QStringLiteral("一")
                     && next1 == QStringLiteral("の") && next2 == QStringLiteral("給料"))
                confirmedReading = QStringLiteral("ツキ");
            else if (surface == QStringLiteral("塩水")
                     && next1.startsWith(QStringLiteral("入れ")))
                confirmedReading = QStringLiteral("シオミズ");
            // 「入れ」は「入れる(イレ)」と「入る(ハイレ)」が同形になる。
            // 確認済み文だけを前後文脈まで含めて限定し、「箱には入れません」や
            // 「塩水を入れ」などの他動詞用法へハイレを波及させない。
            else if (surface == QStringLiteral("入れ")
                     && ((prev1 == QStringLiteral("は")
                          && prev2 == QStringLiteral("に")
                          && prev3 == QStringLiteral("我々")
                          && next1.startsWith(QStringLiteral("ませ")))
                         || (prev1 == QStringLiteral("に")
                             && prev2 == QStringLiteral("塔")
                             && next1 == QStringLiteral("ない"))))
                confirmedReading = QStringLiteral("ハイレ");
            else if (surface == QStringLiteral("分") && prev1 == QStringLiteral("の")
                     && prev2 == QStringLiteral("ここ") && next1 == QStringLiteral("だけ"))
                confirmedReading = QStringLiteral("ブン");
            if (!confirmedReading.isEmpty()) {
                g_dbResultMap.insert(entry.chunkId, i, confirmedReading);
                qDebug() << "[DbLookupThread] confirmed misread guard:"
                         << surface << "->" << confirmedReading;
                if (bertPredictor && bertPredictor->isRegistered(surface)
                    && bertResultIdx < bertResults.size()
                    && bertResults[bertResultIdx].surface == surface)
                    ++bertResultIdx;
                continue;
            }
            const bool preserveSoraSubject = surface == QStringLiteral("空")
                && originalReading == QStringLiteral("ソラ")
                && (next1 == QStringLiteral("が") || baseNext1 == QStringLiteral("が"));
            if (preserveShaSuffix || preserveKanSuffix || preserveDonoHonorific
                || preserveSoraSubject) {
                qDebug() << "[DbLookupThread] preserve suffix reading:" << surface
                         << "->" << originalReading;
                if (bertPredictor && bertPredictor->isRegistered(surface)
                    && bertResultIdx < bertResults.size()
                    && bertResults[bertResultIdx].surface == surface)
                    ++bertResultIdx;
                continue;
            }

            // 実報告で確認した、BERTが正しいMeCab複合語読みを逆補正する文脈。
            // 表層を限定し、同形異音の別用法は引き続きBERTへ渡す。
            const bool preserveReportedCompound =
                (surface == QStringLiteral("内") && originalReading == QStringLiteral("ナイ")
                    && (prev1 == QStringLiteral("与党") || basePrev1 == QStringLiteral("与党")))
                || (surface == QStringLiteral("実") && originalReading == QStringLiteral("ジツ")
                    && (next1 == QStringLiteral("力") || baseNext1 == QStringLiteral("力")))
                || (surface == QStringLiteral("品") && originalReading == QStringLiteral("ヒン")
                    && (next1 == QStringLiteral("の") || baseNext1 == QStringLiteral("の"))
                    && (next2 == QStringLiteral("良さ") || baseNext2 == QStringLiteral("良さ")))
                || (surface == QStringLiteral("長") && originalReading == QStringLiteral("チョウ")
                    && (prev1 == QStringLiteral("料理") || basePrev1 == QStringLiteral("料理")
                        || prev1 == QStringLiteral("メイド") || basePrev1 == QStringLiteral("メイド")))
                || (surface == QStringLiteral("中") && originalReading == QStringLiteral("チュウ")
                    && (prev1 == QStringLiteral("使用") || basePrev1 == QStringLiteral("使用")
                        || prev1 == QStringLiteral("ブレイク") || basePrev1 == QStringLiteral("ブレイク")))
                || (surface == QStringLiteral("当") && originalReading == QStringLiteral("トウ")
                    && (next1 == QStringLiteral("方") || baseNext1 == QStringLiteral("方")))
                || (surface == QStringLiteral("数") && originalReading == QStringLiteral("カズ")
                    && (next1 == QStringLiteral("が") || baseNext1 == QStringLiteral("が")))
                || (surface == QStringLiteral("身体") && originalReading == QStringLiteral("シンタイ"))
                || (surface == QStringLiteral("体") && originalReading == QStringLiteral("タイ"))
                // 所有・能力を表す「〜の力を」はチカラ。MeCabが正しく選んだ
                // チカラをBERT/文脈DBのリョクで逆補正しない。
                // 例: 「ゼロの力を増す」。接尾的な破壊力・治癒力は下の別条件で扱う。
                || (surface == QStringLiteral("力") && originalReading == QStringLiteral("チカラ")
                    && (prev1 == QStringLiteral("の") || basePrev1 == QStringLiteral("の"))
                    && (next1 == QStringLiteral("を") || baseNext1 == QStringLiteral("を")))
                || (surface == QStringLiteral("力") && originalReading == QStringLiteral("リョク")
                    && (prev1 == QStringLiteral("破壊") || basePrev1 == QStringLiteral("破壊")
                        || prev1 == QStringLiteral("治癒") || basePrev1 == QStringLiteral("治癒")))
                // 「光を放っている」の放つ=ハナツ。放っておく=ホウッと
                // 区別し、MeCabがハナッを選んでいる継続相だけBERT逆補正を防ぐ。
                || (surface == QStringLiteral("放っ") && originalReading == QStringLiteral("ハナッ")
                    && (next1 == QStringLiteral("て") || baseNext1 == QStringLiteral("て"))
                    && (next2 == QStringLiteral("いる") || baseNext2 == QStringLiteral("いる")));
            if (preserveReportedCompound) {
                qDebug() << "[DbLookupThread] preserve reported compound:" << surface
                         << "->" << originalReading;
                if (bertPredictor && bertPredictor->isRegistered(surface)
                    && bertResultIdx < bertResults.size()
                    && bertResults[bertResultIdx].surface == surface)
                    ++bertResultIdx;
                continue;
            }

            static const QStringList roomNames = {
                QStringLiteral("謁見"), QStringLiteral("応接"), QStringLiteral("茶"),
                QStringLiteral("床"), QStringLiteral("仏"), QStringLiteral("居"),
                QStringLiteral("客")
            };
            const bool isRoomMa = surface == QStringLiteral("間")
                && (prev1 == QStringLiteral("の") || basePrev1 == QStringLiteral("の"))
                && (roomNames.contains(prev2) || roomNames.contains(basePrev2));
            if (isRoomMa) {
                const QString reading = QStringLiteral("マ");
                g_dbResultMap.insert(entry.chunkId, i, reading);
                qDebug() << "[DbLookupThread] room-name guard:" << surface << "->" << reading;
                if (ProfileManager::instance().settings().other.showReadingLog)
                    logQueue.push(QString("[DB補正/部屋名] %1 → %2").arg(surface, reading));
                // predict()の結果はBERT登録済み表記の出現順なので、この出現分も消費する。
                if (bertPredictor && bertPredictor->isRegistered(surface)
                    && bertResultIdx < bertResults.size()
                    && bertResults[bertResultIdx].surface == surface)
                    ++bertResultIdx;
                continue;
            }

            // BERT候補はここでは確定せず、具体的なContextReadingDb条件を先に評価する。
            // 小規模ヘッドの誤判定がDBの明示条件を覆わないようにする。
            QString bertSuggestedReading;
            if (bertPredictor && bertPredictor->isRegistered(surface)) {
                if (bertResultIdx < bertResults.size() && bertResults[bertResultIdx].surface == surface) {
                    // 例: 旧「長」ヘッドはオサ/ナガしか持たず、料理長の正しい
                    // チョウを必ず別読みにしていた。元読みが学習クラス外なら
                    // BERTでは判定不能なので結果だけ消費し、文脈DBへフォールバックする。
                    if (!originalReading.isEmpty()
                        && !bertPredictor->hasReadingClass(surface, originalReading)) {
                        qDebug() << "[DbLookupThread] BERT skip(class missing):"
                                 << surface << originalReading;
                        ++bertResultIdx;
                    } else {
                    // 学習ヘッドには、過去データ由来のひらがなクラスラベルが含まれる。
                    // 後段のアクセント処理はカタカナ読みを前提とするため、他のDB経路と
                    // 同様にここで表記を統一する（例: 数「すう」→「スウ」）。
                    const QString reading = KanaConverter::hiraganaToKatakana(
                        bertResults[bertResultIdx].reading);
                    bertSuggestedReading = reading;
                    ++bertResultIdx;
                    }
                }
                // トークン化失敗等でこの出現に対応する予測が取れなかった場合のみ
                // 従来のContextReadingDb等へフォールバックする。
            }

            // --- 1. ContextReadingDb を先に試みる ---
            ContextQuery ctxQuery;
            ctxQuery.surface = surface;
            ctxQuery.pos     = (i < entry.mecabPosid.size())
                               ? QString::number(entry.mecabPosid[i]) : QString();
            ctxQuery.originalReading = i < entry.mecabReadings.size()
                ? entry.mecabReadings[i] : QString();
            // 後方（prev）方向：「ような」（よう+な の2トークン）に遭遇したら数えずに読み飛ばす
            {
                int idx = i;      // 次に見る位置の1つ手前から探索開始
                int filled = 0;
                while (filled < ContextReadingDb::LINK_MAX) {
                    --idx;
                    if (idx >= 0 && isYouNaCushion(surfaces, bases, entry.mecabPosid, idx)) {
                        --idx;  // 「よう」も合わせて読み飛ばす（filledは増やさない）
                        continue;
                    }
                    if (idx >= 0) {
                        ctxQuery.prevPos.append((idx < entry.mecabPosid.size())
                            ? QString::number(entry.mecabPosid[idx]) : QString());
                        ctxQuery.prevSurface.append(idx < bases.size() ? bases[idx] : QString());
                    } else {
                        // チャンク境界の外側 → 前チャンク末尾の引き継ぎ文脈を使う
                        int tailIdx = -idx - 1;  // idx=-1→0, idx=-2→1, ...
                        if (tailIdx < entry.prevChunkTailSurfaces.size()) {
                            ctxQuery.prevPos.append(tailIdx < entry.prevChunkTailPosids.size()
                                ? QString::number(entry.prevChunkTailPosids[tailIdx]) : QString());
                            ctxQuery.prevSurface.append(entry.prevChunkTailSurfaces[tailIdx]);
                        } else {
                            break;  // 引き継ぎ文脈も尽きた
                        }
                    }
                    ++filled;
                }
            }
            // 前方（next）方向：同じく「ような」を読み飛ばす
            {
                int idx = i;
                int filled = 0;
                while (filled < ContextReadingDb::LINK_MAX) {
                    ++idx;
                    if (idx + 1 < n && surfaces[idx] == QStringLiteral("よう")
                        && isYouNaCushion(surfaces, bases, entry.mecabPosid, idx + 1)) {
                        ++idx;  // 「な」も合わせて読み飛ばす（filledは増やさない）
                        continue;
                    }
                    if (idx < n) {
                        ctxQuery.nextPos.append((idx < entry.mecabPosid.size())
                            ? QString::number(entry.mecabPosid[idx]) : QString());
                        ctxQuery.nextSurface.append(idx < bases.size() ? bases[idx] : QString());
                    } else {
                        // チャンク境界の外側 → 次チャンク先頭の先読み文脈を使う
                        int headIdx = idx - n;  // idx=n→0, idx=n+1→1, ...
                        if (headIdx < entry.nextChunkHeadSurfaces.size()) {
                            ctxQuery.nextPos.append(headIdx < entry.nextChunkHeadPosids.size()
                                ? QString::number(entry.nextChunkHeadPosids[headIdx]) : QString());
                            ctxQuery.nextSurface.append(entry.nextChunkHeadSurfaces[headIdx]);
                        } else {
                            break;  // 先読み文脈も尽きた
                        }
                    }
                    ++filled;
                }
            }
            qDebug() << "[DbLookupThread] ctx query:" << surface
                     << "pos=" << ctxQuery.pos
                     << "prevPos=" << ctxQuery.prevPos << "prevSurf=" << ctxQuery.prevSurface
                     << "nextPos=" << ctxQuery.nextPos << "nextSurf=" << ctxQuery.nextSurface;
            bool ctxDecided = false;
            QString ctxReading = ctxDb.lookup(ctxQuery, &ctxDecided);
            if (!ctxReading.isEmpty()) {
                QString reading = KanaConverter::hiraganaToKatakana(ctxReading);
                g_dbResultMap.insert(entry.chunkId, i, reading);
                qDebug() << "[DbLookupThread] ctx hit:" << surface << "->" << reading;
                if (ProfileManager::instance().settings().other.showReadingLog)
                    logQueue.push(QString("[DB補正/文脈] %1 → %2").arg(surface, reading));
                continue;
            }

            // 文脈DBが元のMeCab読みを支持した場合は「補正なし」だが判定済み。
            // 空文字を未判定扱いして後段のVocabularyDbで逆補正しない。
            if (ctxDecided) {
                qDebug() << "[DbLookupThread] ctx keep original:" << surface
                         << "reading=" << ctxQuery.originalReading;
                continue;
            }

            // ContextReadingDbに適用可能な条件が無い場合だけBERT候補を使う。
            if (!bertSuggestedReading.isEmpty()) {
                g_dbResultMap.insert(entry.chunkId, i, bertSuggestedReading);
                qDebug() << "[DbLookupThread] bert fallback:" << surface << "->" << bertSuggestedReading;
                if (ProfileManager::instance().settings().other.showReadingLog)
                    logQueue.push(QString("[DB補正/BERT] %1 → %2").arg(surface, bertSuggestedReading));
                continue;
            }

            // --- 2. 既存 VocabularyDb にフォールバック ---
            Vocabulary query;
            query.surface  = surface;
            query.pos      = ctxQuery.pos;
            query.prev_pos = ctxQuery.prevPos.isEmpty() ? QString() : ctxQuery.prevPos[0];
            query.next_pos = ctxQuery.nextPos.isEmpty() ? QString() : ctxQuery.nextPos[0];

            Vocabulary result;
            if (vocabDb.lookupReading(result, query)) {
                QString reading = KanaConverter::hiraganaToKatakana(result.reading);
                g_dbResultMap.insert(entry.chunkId, i, reading);
                qDebug() << "[DbLookupThread] vocab hit:" << surface << "->" << reading;
                if (ProfileManager::instance().settings().other.showReadingLog)
                    logQueue.push(QString("[DB補正/語彙] %1 → %2").arg(surface, reading));
            }
        }
        // ★ このチャンクの全トークン検索完了をFastTextThreadへ通知（非同期レース対策）
        g_dbResultMap.markChunkDone(entry.chunkId);
    }
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    qDebug() << "[DbLookupThread] stopped.";
}
