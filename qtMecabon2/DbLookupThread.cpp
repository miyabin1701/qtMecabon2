// DbLookupThread.cpp
#include "DbLookupThread.h"
#include "Globals.h"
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
    dbLookupQueue.clear();

    while (true) {
        DbLookupEntry entry;
        if (!dbLookupQueue.tryPop(entry, 100)) {
            auto s = PlayStateManager::instance().getPlayState();
            if (s == PlayState::Stop || s == PlayState::PreStop) {
                dbLookupQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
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
            const QString prev1 = i >= 1 ? surfaces.value(i - 1) : QString();
            const QString prev2 = i >= 2 ? surfaces.value(i - 2) : QString();
            const QString basePrev1 = i >= 1 ? bases.value(i - 1) : QString();
            const QString basePrev2 = i >= 2 ? bases.value(i - 2) : QString();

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
                QStringLiteral("人気"), QStringLiteral("親不孝")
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

            // --- 0. BERT登録済み表記はBERT判定を優先(ContextReadingDbより文脈依存判定に強い) ---
            if (bertPredictor && bertPredictor->isRegistered(surface)) {
                if (bertResultIdx < bertResults.size() && bertResults[bertResultIdx].surface == surface) {
                    // 学習ヘッドには、過去データ由来のひらがなクラスラベルが含まれる。
                    // 後段のアクセント処理はカタカナ読みを前提とするため、他のDB経路と
                    // 同様にここで表記を統一する（例: 数「すう」→「スウ」）。
                    const QString reading = KanaConverter::hiraganaToKatakana(
                        bertResults[bertResultIdx].reading);
                    g_dbResultMap.insert(entry.chunkId, i, reading);
                    qDebug() << "[DbLookupThread] bert hit:" << surface << "->" << reading;
                    if (ProfileManager::instance().settings().other.showReadingLog)
                        logQueue.push(QString("[DB補正/BERT] %1 → %2").arg(surface, reading));
                    ++bertResultIdx;
                    continue;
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
            QString ctxReading = ctxDb.lookup(ctxQuery);
            if (!ctxReading.isEmpty()) {
                QString reading = KanaConverter::hiraganaToKatakana(ctxReading);
                g_dbResultMap.insert(entry.chunkId, i, reading);
                qDebug() << "[DbLookupThread] ctx hit:" << surface << "->" << reading;
                if (ProfileManager::instance().settings().other.showReadingLog)
                    logQueue.push(QString("[DB補正/文脈] %1 → %2").arg(surface, reading));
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
