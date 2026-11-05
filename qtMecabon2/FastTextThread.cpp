// fasttextthread.cpp
#include "fasttextthread.h"
#include "PlayState.h"
#include "Globals.h"
#include "PipelineWaitTrace.h"
#include "DbResultMap.h"
#include "KanaConverter.h"
#include "profilemanager.h"
#include "MecabDllWrapper.h"
#include <QRegularExpression>
#include <QSet>
#include <qDebug>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

extern QString convertKanaToVoiceVoxStyle(const QString& src);

// ── アクセント辞書引きフォールバック関連ヘルパ ──────────────────────────
// 拗音等、直前の文字と結合して1拍を構成する小書きカタカナ（拍としては数えない）。
// 促音「ッ」は独立した1拍として扱うため対象外。
static bool isSmallCombiningKana(QChar c)
{
    switch (c.unicode()) {
    case 0x30A1: case 0x30A3: case 0x30A5: case 0x30A7: case 0x30A9: // ァィゥェォ
    case 0x30E3: case 0x30E5: case 0x30E7:                            // ャュョ
    case 0x30EE:                                                      // ヮ
        return true;
    default:
        return false;
    }
}

// カタカナの拍数を数える（AccentAdjustDialog::calcMoraCount と同等の簡易版）
// ※ 拗音（キョ・シャ等）は直前の文字と合わせて1拍のため、小書き文字自体は
//    拍として数えない（数えるとモーラ数がズレ、applyAccentMarkFromDict()が
//    拗音の途中（例:「キ」と「ョ」の間）にマークを割り込ませてしまう）。
static int calcMoraCountForAccentFallback(const QString& kana)
{
    int count = 0;
    for (const QChar& c : kana) {
        ushort u = c.unicode();
        if (u < 0x30A0 || u > 0x30FF) continue;
        if (isSmallCombiningKana(c)) continue;
        count++;
    }
    return qMax(count, 1);
}

// surface（表層形）をMeCab辞書に単独で引かせ、begin_nodes(全候補ノード)の中から
// 読み（発音優先・読みフォールバック）が targetReading と一致するノードの
// アクセント欄（feature[9]、"型/モーラ数" 形式、例 "0/3"）を返す。見つからなければ空文字。
// ※ getBosNode（最良パスのみ）ではなく begin_nodes（同一位置の全候補）を使うのは、
//    同一surfaceに複数の読みがある場合に「補正後の読みに対応するアクセント」を
//    確実に取得するため（最良パスは補正前の読みを指しているかもしれない）。
static QString lookupAccentStringForReading(const QString& surface, const QString& targetReading)
{
    if (surface.isEmpty() || targetReading.isEmpty()) return QString();

    auto& wrapper = MecabDllWrapper::instance();
    mecab_model_t* model = wrapper.getSharedModel();
    if (!model) return QString();
    mecab_t* tagger = wrapper.createTagger(model);
    mecab_lattice_t* lattice = wrapper.createLattice(model);
    if (!tagger || !lattice) {
        if (lattice) wrapper.destroyLattice(lattice);
        if (tagger) wrapper.destroyTagger(tagger);
        return QString();
    }

    QByteArray utf8 = surface.toUtf8();
    wrapper.setSentence(lattice, utf8.constData());
    wrapper.parseLattice(tagger, lattice);

    QString accentStr;
    bool hasParticleCandidate = false;
    for (const mecab_node_t* node = wrapper.getBeginNodes(lattice, 0); node; node = node->bnext) {
        if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
        const QString nodeSurface = QString::fromUtf8(node->surface, node->length);
        if (nodeSurface != surface) continue;  // surface全体に一致するノードのみ対象

        const QString feature = QString::fromUtf8(node->feature);
        const QStringList parts = feature.split(',');
        if (parts.size() < 8) continue;
        const QString pronunciation = parts.size() >= 9 ? parts.at(8) : QString();
        const QString reading       = parts.at(7);
        if (pronunciation != targetReading && reading != targetReading) continue;

        // 助詞は前の内容語に無核（トーンレス）で付属するのが日本語アクセントの原則で、
        // 独自の下がり目を持たない。辞書上の単独エントリ（例:「の」=1/1）をそのまま
        // フォールバック適用すると、本来1文節だった語が補正等で複数トークンに分裂した際に
        // 助詞側へ不要なマークが新規生成されてしまう（例:「今日/の」→「キ'ョウ/ノ'」）。
        // 同一表記・同一読みの候補ノードの中に助詞の解釈が1つでもあれば
        // （動詞活用形「のる」等、他の同形異音語候補が探索順で先に見つかっていても）
        // 助詞として扱い、マーク無し（空文字）を優先する。
        if (parts.at(0) == QStringLiteral("助詞")) {
            hasParticleCandidate = true;
            continue;
        }

        if (accentStr.isEmpty() && parts.size() >= 10 && parts.at(9).contains('/')) {
            accentStr = parts.at(9);
        }
    }

    if (hasParticleCandidate) accentStr.clear();

    wrapper.destroyLattice(lattice);
    wrapper.destroyTagger(tagger);
    return accentStr;
}

// マーク無しカタカナ kana に、辞書アクセント欄 accentStr("型/モーラ数") からマークを1つ挿入する。
// 型0（平板型）はVoiceVoxの表記慣習に合わせ句末にマークを置く。型n（n>=1）はn拍目の直後に置く。
// 拗音（キョ等の小書き文字）は直前の文字と合わせて1拍のため、calcMoraCountForAccentFallback()と
// 同様に拍として数えず、マーク挿入位置も小書き文字を含めた拍の末尾までずらす
// （そうしないと「キョウ」の途中「キ」と「ョ」の間にマークが割り込む＝AquesTalk記法として不正になる）。
static QString applyAccentMarkFromDict(const QString& kana, const QString& accentStr)
{
    if (kana.isEmpty() || !accentStr.contains('/')) return kana;
    const int accentType = accentStr.section('/', 0, 0).toInt();
    const int moraCount = calcMoraCountForAccentFallback(kana);
    const int dropAfterMora = (accentType <= 0) ? moraCount : qMin(accentType, moraCount);

    int seen = 0;
    for (int i = 0; i < kana.length(); ++i) {
        const QChar c = kana.at(i);
        ushort u = c.unicode();
        if (u >= 0x30A0 && u <= 0x30FF) {
            if (isSmallCombiningKana(c)) {
                continue;  // 直前の文字と結合して1拍を構成するため、拍としてカウントしない
            }
            ++seen;
            if (seen == dropAfterMora) {
                int insertPos = i + 1;
                // 直後に続く拗音（小書き文字）も同じ拍に含めるため、挿入位置をずらす
                while (insertPos < kana.length() && isSmallCombiningKana(kana.at(insertPos))) {
                    ++insertPos;
                }
                return kana.left(insertPos) + QStringLiteral("'") + kana.mid(insertPos);
            }
        }
    }
    return kana + QStringLiteral("'");  // フォールバック: 句末
}

// VoiceVox生カナ（_/'付き）のアクセントマーカーを補正後カナに再挿入する
// rawKana例: "イタダ_キタイト オモイマ_ス"  corrected例: "イタダキ タイ ト オモイ マス"
// rawKana の各アクセント句（/区切り、スペース区切り）について、
// マーカーを除去した形を corrected（スペース除去）内で検索し、見つかれば再挿入する
// alignedSurfaces: corrected をスペースで分割したトークンと同じ並び順・同じ個数のsurface（表層形）リスト。
// 呼び出し元がMeCabトークン単位で1:1対応するsurfaceを把握している場合のみ渡す（省略可）。
// 文字列マッチによるマーカー移植が失敗したトークンについて、辞書アクセント引きでの
// フォールバック補完に使う（DB補正/Juman++補正でVoiceVoxの元テキストと不一致になった場合の対策）。
static QString reinsertAccentMarkers(const QString& rawKana, const QString& corrected,
                                      const QStringList& alignedSurfaces = QStringList())
{
    if (rawKana.isEmpty() || (!rawKana.contains('_') && !rawKana.contains('\''))) return corrected;

    // corrected をスペースなし文字列で扱う（検索用）
    // MeCab側をVoiceVox表記に正規化（照合専用・再生には影響しない）
    // convertKanaToVoiceVoxStyle に加え、本体では無効化されている変換も照合用に適用する
    auto normalizeForMatch = [](const QString& s) {
        QString r = convertKanaToVoiceVoxStyle(s);
        // convertKanaToVoiceVoxStyle 本体でコメントアウトされているが
        // VoiceVox発声では使われる表記 → 照合用のみ変換
        r.replace("トウ", "トオ");
        r.replace("ドウ", "ドオ");
        return r;
    };
    const QString corrFlat = QString(corrected).remove(' ');
    const QString corrFlatNorm = normalizeForMatch(corrFlat);

    // rawKana をスペース・/で分割してアクセント句単位に
    // まず / をスペースに統一してからスペース分割
    QString rawNorm = rawKana;
    rawNorm.replace('/', ' ');
    const QStringList rawTokens = rawNorm.split(' ', Qt::SkipEmptyParts);

    // corrected トークン（スペース区切り）
    QStringList corrTokens = corrected.split(' ', Qt::SkipEmptyParts);

    // corrTokens のMeCab→VoiceVox正規化済みリスト（照合用のみ・出力には元のcorrTokensを使う）
    QStringList corrTokensNorm;
    for (const QString& t : corrTokens)
        corrTokensNorm << normalizeForMatch(t);

    // corrTokens と1:1対応するsurfaceリスト（辞書アクセント引きフォールバック用）。
    // 個数が合わない場合は対応不能とみなし空のまま扱う（フォールバック処理は自動的にスキップされる）。
    QStringList surfacesLocal = (alignedSurfaces.size() == corrTokens.size()) ? alignedSurfaces : QStringList();

    // 既にrawTokのマークを移植済みのcorrTokensインデックスを記録する。
    // 同じ読み（例:「ソオ」）が文中に複数回出現する場合、これが無いと毎回先頭側の
    // 同一インデックスに再マッチしてしまい、後方の実際の出現がマーク無しのまま
    // 取り残される（kana解析失敗の一因）。
    QVector<bool> consumed(corrTokens.size(), false);

    for (const QString& rawTok0 : rawTokens) {
        // VoiceVoxアクセント句内に「、」が含まれる場合（例: "_ヒキト'バサレ、ニ'、サン'ニン"）は
        // 「、」で分割してサブフレーズごとに処理する。
        // corrFlat には「、」が含まれないため、分割しないと indexOf が -1 になりスキップされる。
        const QStringList subToks = rawTok0.split(u'、', Qt::SkipEmptyParts);
        for (const QString& rawTok : subToks) {
        if (!rawTok.contains('_') && !rawTok.contains('\'')) continue;

        // マーカー除去（VoiceVox表記のまま）
        QString stripped = rawTok;
        stripped.remove('_');
        stripped.remove('\'');
        if (stripped.isEmpty()) continue;
        // VoiceVox側はオ表記のまま、MeCab側（corrFlatNorm）がオ表記に正規化済みなので直接比較
        if (corrFlatNorm.indexOf(stripped) < 0) continue;

        // corrTokens 内で対応するトークン連続を探して rawTok に置換
        // MeCab側はcorrTokensNorm（ウ→オ正規化済み）でVoiceVox stripped と比較
        // ※未消費（consumed==false）のトークンのみを対象にすることで、同一読みの
        //   重複出現を正しく別々のトークンへ割り当てる。
        bool singleMatched = false;
        for (int ti = 0; ti < corrTokens.size(); ++ti) {
            if (!consumed[ti] && corrTokensNorm[ti] == stripped) {
                corrTokens[ti] = rawTok;
                consumed[ti] = true;
                singleMatched = true;
                break;
            }
        }
        if (singleMatched) continue;
        // 複数トークンにまたがる場合（例: "イタダキ タイト" → "イタダ_キタイト"）
        bool multiMatched = false;
        for (int ti = 0; ti < corrTokens.size() && !multiMatched; ++ti) {
            if (consumed[ti]) continue;
            QString joined, joinedNorm;
            int tj = ti;
            while (tj < corrTokens.size()) {
                joined     += corrTokens[tj];
                joinedNorm += corrTokensNorm[tj];
                if (joinedNorm == stripped) {
                    corrTokens[ti] = rawTok;
                    consumed[ti] = true;
                    for (int k = tj; k > ti; --k) {
                        corrTokens.removeAt(k);
                        corrTokensNorm.removeAt(k);
                        consumed.removeAt(k);
                        if (!surfacesLocal.isEmpty()) surfacesLocal.removeAt(k);
                    }
                    multiMatched = true;
                    break;
                }
                if (joinedNorm.length() >= stripped.length()) break;
                ++tj;
            }
        }
        if (multiMatched) continue;

        // 読み補正が1文字だけの場合（例: VoiceVox=ナニドメカ、補正後=ナンドメカ）は
        // 完全一致しないが、同じアクセント句のまま扱うべき。連続トークンを結合した
        // 正規化文字列が同長・1文字差なら、VoiceVoxのマーカー位置だけを補正後文字列へ
        // 移植する。これを行わないと辞書フォールバックが「ナ'ン ドメ'カ」のように
        // トークンごとの別アクセント句へ分裂させる。
        bool oneKanaMatched = false;
        for (int ti = 0; ti < corrTokens.size() && !oneKanaMatched; ++ti) {
            if (consumed[ti]) continue;
            QString joined, joinedNorm;
            int tj = ti;
            while (tj < corrTokens.size()) {
                joined += corrTokens[tj];
                joinedNorm += corrTokensNorm[tj];
                if (joinedNorm.length() == stripped.length()) {
                    int differences = 0;
                    for (int ci = 0; ci < stripped.length(); ++ci) {
                        if (joinedNorm.at(ci) != stripped.at(ci)) ++differences;
                    }
                    if (differences == 1 && joined.length() == stripped.length()) {
                        QString marked;
                        int correctedIndex = 0;
                        for (const QChar ch : rawTok) {
                            if (ch == QLatin1Char('_') || ch == QLatin1Char('\'')) {
                                marked += ch;
                            } else if (correctedIndex < joined.length()) {
                                marked += joined.at(correctedIndex++);
                            }
                        }
                        corrTokens[ti] = marked;
                        consumed[ti] = true;
                        for (int k = tj; k > ti; --k) {
                            corrTokens.removeAt(k);
                            corrTokensNorm.removeAt(k);
                            consumed.removeAt(k);
                            if (!surfacesLocal.isEmpty()) surfacesLocal.removeAt(k);
                        }
                        oneKanaMatched = true;
                    }
                    break;
                }
                if (joinedNorm.length() > stripped.length()) break;
                ++tj;
            }
        }
        } // end for subToks
    }

    // ★ 辞書アクセント引きフォールバック: 上記の文字列マッチでマーカーを移植できなかった
    // （＝マーク無しのまま残った）トークンについて、MeCab辞書の元アクセント欄を
    // surface+補正後読みで検索し直し、見つかればそこからマークを直接算出して補う。
    // VoiceVoxの元テキストとの一致に頼らないため、DB補正/Juman++補正で読みが変わり
    // 文字列マッチが失敗するケース（kana解析失敗 result=13 の主因）でも解決できる。
    if (!surfacesLocal.isEmpty()) {
        for (int i = 0; i < corrTokens.size(); ++i) {
            if (corrTokens[i].contains('_') || corrTokens[i].contains('\'')) continue;  // 既にマーク有り
            if (corrTokens[i].isEmpty() || surfacesLocal[i].isEmpty()) continue;
            const QString accentStr = lookupAccentStringForReading(surfacesLocal[i], corrTokens[i]);
            if (!accentStr.isEmpty()) {
                const QString marked = applyAccentMarkFromDict(corrTokens[i], accentStr);
                qDebug() << "[AccentFallback] 辞書アクセント適用:" << surfacesLocal[i] << corrTokens[i] << "->" << marked << "(" << accentStr << ")";
                corrTokens[i] = marked;
            } else if (corrTokens[i] == QStringLiteral("ンテウト") || corrTokens[i] == QStringLiteral("ンテク")) {
                // 句読点プレースホルダは後段（TtsSynthesisThread等）で文字列として
                // 丸ごと検索・除去される特殊トークンのため、ここでは一切触れない。
                // マークを付けてしまうと除去時に「'」だけが孤立して残り、
                // マーク無しの空フレーズと化してkana解析失敗を引き起こす。
                continue;
            } else {
                // 助詞等、独自の下がり目を持たない語（lookupAccentStringForReadingが
                // 助詞候補ありと判定し空文字を返したケース、または辞書に該当ノードが
                // 見つからなかったケース）。
                // VoiceVoxのAquesTalk風記法では1文節（'/'区切り）につき必ず1個のマークが
                // 必要で、マーク無しの単独トークンをそのまま独立フレーズにすると
                // kana解析失敗(result=13)になる（実測: "accent not found in accent phrase: ノ"）。
                // 直前（無ければ直後）の、プレースホルダでも空でもない実トークンに
                // スペース無しで融合させ、独自フレーズ化を防ぐ。
                int prev = i - 1;
                while (prev >= 0 && (corrTokens[prev].isEmpty() ||
                                      corrTokens[prev] == QStringLiteral("ンテウト") ||
                                      corrTokens[prev] == QStringLiteral("ンテク"))) {
                    --prev;
                }
                if (prev >= 0) {
                    corrTokens[prev] += corrTokens[i];
                    corrTokens[i].clear();
                    continue;
                }
                int next = i + 1;
                while (next < corrTokens.size() && (corrTokens[next].isEmpty() ||
                                                     corrTokens[next] == QStringLiteral("ンテウト") ||
                                                     corrTokens[next] == QStringLiteral("ンテク"))) {
                    ++next;
                }
                if (next < corrTokens.size()) {
                    corrTokens[next] = corrTokens[i] + corrTokens[next];
                    corrTokens[i].clear();
                    continue;
                }
                // 融合先が全く無い（文全体が1トークンのみ等）場合はクラッシュ回避を
                // 優先し、句末にマークを付けるフォールバックに留める
                corrTokens[i] += QStringLiteral("'");
            }
        }
    }

    QStringList finalTokens;
    for (const QString& t : corrTokens) {
        if (!t.isEmpty()) finalTokens << t;
    }
    return finalTokens.join(' ');
}

FastTextThread::FastTextThread(QObject* parent)
    : QThread(parent)
{
#if 0
	bool retcode = false;

		m_TtsSynthesisThread = new TtsSynthesisThread(this);
		connect(m_TtsSynthesisThread, &QThread::finished, m_TtsSynthesisThread, &QObject::deleteLater);
//		m_TtsSynthesisThread->start();
		retcode =
		connect(m_TtsSynthesisThread, &TtsSynthesisThread::linePlaybackStarted,
				this, &FastTextThread::onLinePlaybackStarted/*, Qt::QueuedConnection*/);
#endif
}

void FastTextThread::onLinePlaybackStarted(int lineNumber)
{

	emit linePlaybackStarted(lineNumber);
}

void FastTextThread::run() {
bool retcode = false;
#if 0
//	TtsSynthesisThread* m_TtsSynthesisThread = nullptr;
	if (!m_TtsSynthesisThread) {
		m_TtsSynthesisThread = new TtsSynthesisThread(this);
		connect(m_TtsSynthesisThread, &QThread::finished, m_TtsSynthesisThread, &QObject::deleteLater);
		retcode =
		connect(m_TtsSynthesisThread, &TtsSynthesisThread::linePlaybackStarted,
				this, &FastTextThread::onLinePlaybackStarted/*, Qt::QueuedConnection*/);
	}
		m_TtsSynthesisThread->start();
#endif 
	fastTextQueue.clear();  // 残っている入力を破棄
	runFlags.fetch_or(Thread_FastText);
	PipelineWaitTrace outputBackpressure("FastText", "ttsQueue-full");
    PipelineWaitTrace inputWait("FastText", "fastTextQueue-empty");
    while (true) {
        FastTextEntry entry;
        if (!fastTextQueue.tryPop(entry, 100)) {
			inputWait.setWaiting(true);
            // キューが空のときだけ Stop チェック
            auto currentState = PlayStateManager::instance().getPlayState();
            if (currentState == PlayState::Stop || currentState == PlayState::PreStop) {
                fastTextQueue.clear();
                break;
            }
            QThread::msleep(10);
            continue;
        }
		inputWait.setWaiting(false);

        if (!entry.isValid()) {
            continue;
        }
		PipelineBusyGuard busyGuard;  // 次段へpushし終えるまで「処理中」を表明（全文終端の自動Stop誤判定防止）
		qDebug() << "FastTextThread::run():" << entry.voicevoxKana;

        TtsEntry ttsEntry;
        ttsEntry.lineNumber   = entry.lineNumber;
        ttsEntry.chunkId      = entry.chunkId;  // ★ 再生履歴での同一行内チャンク識別用
        ttsEntry.originalText = entry.originalText;
        ttsEntry.rawOriginalText = entry.rawOriginalText;  // ★数字読み変換前の原文
        ttsEntry.mecabKana     = entry.mecabKana;
        ttsEntry.mecabBaseForm = entry.mecabBaseForm;
        ttsEntry.mecabPosid   = entry.mecabPosid;
        ttsEntry.voicevoxKana = entry.voicevoxKana;
        ttsEntry.wavData      = nullptr;
        ttsEntry.prevChunkTailPosid = entry.prevChunkTailPosid;
        ttsEntry.jumanMap = entry.jumanMap;  // Juman++結果を引き継ぐ（AnalysisThreadで再利用）

        // ★ チャンク境界読み補正: 前チャンク末尾surface + 先頭surface の2語でMeCab再解析
        // チャンク分割でコンテキストが切れて誤読するケース（例: 二本|角→カク）への対策
        qDebug() << "[ChunkBoundary] prevTail=" << entry.prevChunkTailSurface << "orig=" << entry.originalText.left(20);
        if (!entry.prevChunkTailSurface.isEmpty()) {
            static const QRegularExpression reKanjiCheck(R"([一-龯々〆ヵヶ])");
            const QStringList surfaces0 = entry.originalText.split(u' ', Qt::SkipEmptyParts);
            qDebug() << "[ChunkBoundary] first=" << (surfaces0.isEmpty() ? "(empty)" : surfaces0.first()) << "hasKanji=" << (!surfaces0.isEmpty() && reKanjiCheck.match(surfaces0.first()).hasMatch());
            // 「来」(カ変動詞)は活用形(コ/キ/キタ/クル/クレ...)が後続語で決まるため、
            // 前チャンク末尾+「来」単体の2語再解析では正しい読みを判定できない（常にキ等の既定形になりがち）。
            // 例: 来ない(コナイ)が prevTail+来 だけの再解析でキと誤判定される。
            static const QSet<QString> boundaryProbeExcluded = { QStringLiteral("来") };
            if (!surfaces0.isEmpty() && reKanjiCheck.match(surfaces0.first()).hasMatch()
                && !boundaryProbeExcluded.contains(surfaces0.first())) {
                auto& wrapper = MecabDllWrapper::instance();
                mecab_model_t* model = wrapper.getSharedModel();
                if (model) {
                    mecab_t* tagger = wrapper.createTagger(model);
                    mecab_lattice_t* lattice = wrapper.createLattice(model);
                    if (!tagger || !lattice) {
                        if (lattice) wrapper.destroyLattice(lattice);
                        if (tagger) wrapper.destroyTagger(tagger);
                    }
                    if (tagger && lattice) {
                        // 2語を結合してMeCab解析
                        QString probe = entry.prevChunkTailSurface + surfaces0.first();
                        QByteArray utf8 = probe.toUtf8();
                        wrapper.setSentence(lattice, utf8.constData());
                        wrapper.parseLattice(tagger, lattice);
                        // 先頭トークンの読みを取得
                        const mecab_node_t* node = wrapper.getBosNode(lattice);
                        QString newKana;
                        bool foundPrev = false;
                        for (; node; node = node->next) {
                            if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
                            QString s = QString::fromUtf8(node->surface, node->length);
                            if (s == entry.prevChunkTailSurface) { foundPrev = true; continue; }
                            // prevChunkTailSurface の直後トークンが先頭surfaceと一致すれば読みを取得
                            if (foundPrev && s == surfaces0.first()) {
                                newKana = KanaConverter::extractKanaFromFeature(
                                    QString::fromUtf8(node->feature));
                                newKana = convertKanaToVoiceVoxStyle(newKana);
                                break;
                            }
                            foundPrev = false;  // prevTail の直後でないトークンはリセット
                        }
                        wrapper.destroyLattice(lattice);
                        wrapper.destroyTagger(tagger);
                        // 読みが変わっていれば mecabKana の先頭トークンを補正
                        if (!newKana.isEmpty()) {
                            QStringList mecabKanas = ttsEntry.mecabKana.split(u' ');
                            // Juman++補正優先: 補正前(origMecabKana)と補正後(mecabKana)が異なれば境界補正スキップ
                            // 例: 止め ヤメ→トメタ(Juman++) の後に境界補正がヤメを返しても上書きしない
                            QStringList origMecabKanas = entry.origMecabKana.split(u' ');
                            bool jumanAlreadyCorrected = !mecabKanas.isEmpty()
                                && !origMecabKanas.isEmpty()
                                && mecabKanas.first() != origMecabKanas.first();
                            if (!jumanAlreadyCorrected && !mecabKanas.isEmpty() && mecabKanas.first() != newKana) {
                                // VoiceVox仲裁: VoiceVoxが元読み(mecabKanas.first)で始まり新読み(newKana)で始まらない場合はスキップ
                                // 例: 外 ソト→ホカ のとき VoiceVox=ソトデ… → ソト維持
                                // startsWith を使うのは境界補正が常に先頭トークン対象のため。
                                // 旧: contains + 2文字以上限定だったが、1文字読み（診 ミ 等）が
                                // ガード対象外になり誤上書きされるバグがあったため startsWith に変更し文字数制限を撤廃
                                const QString& origKana = mecabKanas.first();
                                bool vvHasOrig = entry.voicevoxKana.startsWith(origKana);
                                bool vvHasNew  = entry.voicevoxKana.startsWith(newKana);
                                bool skipByVv  = vvHasOrig && !vvHasNew;
                                if (skipByVv) {
                                    qDebug() << "[ChunkBoundary] skip(VoiceVox agrees orig):" << surfaces0.first()
                                             << origKana << "!->" << newKana;
                                    if (ProfileManager::instance().settings().other.showReadingLog)
                                        logQueue.push(QString("  境界補正skip: %1 %2→%3(VV仲裁)")
                                            .arg(surfaces0.first(), origKana, newKana));
                                } else {
                                    qDebug() << "[ChunkBoundary] " << surfaces0.first()
                                             << mecabKanas.first() << "->" << newKana;
                                    if (ProfileManager::instance().settings().other.showReadingLog)
                                        logQueue.push(QString("  境界補正:  %1 %2→%3")
                                            .arg(surfaces0.first(), mecabKanas.first(), newKana));
                                    mecabKanas[0] = newKana;
                                    ttsEntry.mecabKana = mecabKanas.join(u' ');
                                }
                            }
                        }
                    }
                }
            }
        }

        // ★ DB補正マージ: vocabulary.sqlite でヒットしたトークンを置換
        if (entry.chunkId != 0) {
            // openjtalkQueue/dbLookupQueue は並行パイプラインで同期を取っていないため、
            // DbLookupThread（BACKGROUND優先度・SQLite小クエリ多発で低速）のこのチャンクの
            // 検索が終わる前にここへ到達すると、間に合わなかった補正が握り潰される
            // （例: 何日→なんにち のContextReadingDb補正が欠落し「なにひ」になる）。
            // 最大500msだけ完了を待つ（Stop/PreStop要求時は即座に抜ける）。
            if (!entry.longTokenNBestAdopted) {
                QElapsedTimer waitTimer; waitTimer.start();
                while (!g_dbResultMap.isChunkDone(entry.chunkId) && waitTimer.elapsed() < 500) {
                    auto s = PlayStateManager::instance().getPlayState();
                    if (s == PlayState::Stop || s == PlayState::PreStop) break;
                    QThread::msleep(5);
                }
            }
            const QStringList surfaces = entry.originalText.split(u' ');
            static const QRegularExpression reKanji(R"([一-龯々〆ヵヶ])");
            QVector<bool> corrected(surfaces.size(), false);
            QStringList correctedSurfaces = surfaces;  // MeCab 分かち書き（補正済み表層形）
            bool hasCorrection = false;

            const QStringList mecabKanas = ttsEntry.mecabKana.split(u' ');  // 境界補正済みを参照
            const QStringList origMecabKanas = entry.origMecabKana.split(u' ');  // Juman++補正前
            QStringList dbCorrectionLog;  // 読み解析ログ用
            for (int i = 0; i < surfaces.size(); ++i) {
                if (!reKanji.match(surfaces[i]).hasMatch()) continue;
                // Juman++combined補正で次トークンが吸収済み（スロットclear）の場合、
                // ContextReadingDb等の単一トークン向け補正を適用すると吸収された分の読みが
                // 丸ごと消えてしまう（例: 何度→ナンド のうち「ド」が消失）。
                // 次スロットが「補正前は読みがあったのに補正後は空」＝吸収済みと判定してスキップ。
                bool nextAbsorbedByJuman = (i + 1 < mecabKanas.size()) && mecabKanas[i + 1].isEmpty()
                    && (i + 1 < origMecabKanas.size()) && !origMecabKanas[i + 1].isEmpty();
                if (nextAbsorbedByJuman) {
                    qDebug() << "[FastTextThread] DB補正skip(Juman++combined吸収済み):" << surfaces[i];
                    continue;
                }
                // Juman++優先: このトークン自体が既にJuman++で補正済み（例: 大 オオ→ダイ）なら
                // ContextReadingDb/VocabularyDbの文脈非依存デフォルト値で上書きしない。
                // DbLookupThreadはJuman++の結果を知らず独立に走るため、素通しだと
                // 「大歓迎」等でJuman++の正しい補正(ダイ)がDB補正のデフォルト(オオ)に
                // 握り潰される（ChunkBoundary補正と同型の優先順位バグ）。
                bool jumanAlreadyCorrectedThis = (i < mecabKanas.size()) && (i < origMecabKanas.size())
                    && !origMecabKanas[i].isEmpty() && mecabKanas[i] != origMecabKanas[i];
                if (jumanAlreadyCorrectedThis) {
                    qDebug() << "[FastTextThread] DB補正skip(Juman++既補正優先):" << surfaces[i] << mecabKanas[i];
                    continue;
                }
                // N-bestで境界が変わったチャンクに、旧MeCab境界のtokenIndex結果を
                // 当てると別語を補正してしまう。該当チャンクは安全側でDB補正を見送る。
                QString dbReading = entry.longTokenNBestAdopted
                    ? QString()
                    : g_dbResultMap.lookup(entry.chunkId, i);
                // 補正生成側で防いだ結果が間に合わない場合や、古い結果が残る経路への
                // 最終安全弁。元のMeCab読みがシャなら「者」は人・職業等の接尾成分なので、
                // 文脈非依存の既定値モノで上書きしない。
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
                    QStringLiteral("せし"), QStringLiteral("し")
                };
                // チャンク先頭の「者」も、境界直前の語を使ってモノ／シャを判定する。
                const QString personPrev = i > 0 ? surfaces[i - 1] : entry.prevChunkTailSurface;
                const bool isVerifiedMonoPerson = surfaces[i] == QStringLiteral("者")
                    && monoPersonPrev.contains(personPrev);
                const bool isPersonSuffixSha = surfaces[i] == QStringLiteral("者")
                    && dbReading == QStringLiteral("モノ")
                    && i < mecabKanas.size()
                    && mecabKanas[i] == QStringLiteral("シャ")
                    && !isVerifiedMonoPerson;
                if (isPersonSuffixSha) {
                    qDebug() << "[FastTextThread] DB補正skip(接尾の者=シャ):" << surfaces[i];
                    if (ProfileManager::instance().settings().other.showReadingLog)
                        logQueue.push(QString("  DB補正skip: %1 %2→モノ(接尾の者=シャ)")
                            .arg(surfaces[i], mecabKanas[i]));
                    continue;
                }
                // 漢字語に続く「車」をMeCabが「シャ」と解析した場合は、複合語の接尾成分。
                // 文脈非依存の既定値「クルマ」で上書きすると、荷馬 車（ニウマ シャ）等を
                // さらに「ニウマ クルマ」へ壊すため、MeCabの「シャ」を維持する。
                const bool isCompoundSha = surfaces[i] == QStringLiteral("車")
                    && dbReading == QStringLiteral("クルマ")
                    && i > 0
                    && reKanji.match(surfaces[i - 1]).hasMatch()
                    && i < mecabKanas.size()
                    && mecabKanas[i] == QStringLiteral("シャ");
                if (isCompoundSha) {
                    qDebug() << "[FastTextThread] DB補正skip(複合語の車=シャ):"
                             << surfaces[i - 1] << surfaces[i];
                    if (ProfileManager::instance().settings().other.showReadingLog)
                        logQueue.push(QString("  DB補正skip: %1 %2→クルマ(複合語の車=シャ)")
                            .arg(surfaces[i], mecabKanas[i]));
                    continue;
                }
                // 漢字語に続く「種」をMeCabが「シュ」と解析した場合は種類を表す接尾成分。
                // 文脈非依存の既定値「タネ」で上書きすると「人間 種」等を壊すため、
                // MeCabの「シュ」を維持する。単独の種やMeCabがタネとした用法には影響しない。
                const bool isCompoundShu = surfaces[i] == QStringLiteral("種")
                    && dbReading == QStringLiteral("タネ")
                    && i > 0
                    && reKanji.match(surfaces[i - 1]).hasMatch()
                    && i < mecabKanas.size()
                    && mecabKanas[i] == QStringLiteral("シュ");
                if (isCompoundShu) {
                    qDebug() << "[FastTextThread] DB補正skip(複合語の種=シュ):"
                             << surfaces[i - 1] << surfaces[i];
                    if (ProfileManager::instance().settings().other.showReadingLog)
                        logQueue.push(QString("  DB補正skip: %1 %2→タネ(複合語の種=シュ)")
                            .arg(surfaces[i], mecabKanas[i]));
                    continue;
                }
                // 生成側と同じ「空が」の最終安全弁。並行処理のタイミング差や
                // 古いBERT結果が残る経路でも、正しいソラをカラへ上書きしない。
                const bool isSkySubject = surfaces[i] == QStringLiteral("空")
                    && dbReading == QStringLiteral("カラ")
                    && i + 1 < surfaces.size()
                    && surfaces[i + 1] == QStringLiteral("が")
                    && i < mecabKanas.size()
                    && mecabKanas[i] == QStringLiteral("ソラ");
                if (isSkySubject) {
                    qDebug() << "[FastTextThread] DB補正skip(空が=ソラ):" << surfaces[i];
                    if (ProfileManager::instance().settings().other.showReadingLog)
                        logQueue.push(QString("  DB補正skip: %1 %2→カラ(空が=ソラ)")
                            .arg(surfaces[i], mecabKanas[i]));
                    continue;
                }
                if (!dbReading.isEmpty()) {
                    correctedSurfaces[i] = dbReading;
                    corrected[i] = true;
                    hasCorrection = true;
                    qDebug() << "[FastTextThread] DB補正:" << surfaces[i] << "->" << dbReading;
                    dbCorrectionLog << QString("%1→%2").arg(surfaces[i], dbReading);
                }
            }
            // kanaOnly と1:1対応するsurfaceリスト（辞書アクセント引きフォールバック用）。
            // kanaOnly と全く同じ条件でappend/skipすることで、必ず1:1対応を保つ。
            QStringList kanaOnlySurfaces;
            if (hasCorrection) {
                // DB補正あり: 未補正トークンも MeCab 読みで埋めてフルカナ文字列にする
                // （漢字+カナ混在だと VoiceVox が残りの漢字を誤読するため）
                QStringList kanaOnly;
                for (int i = 0; i < surfaces.size(); ++i) {
                    if (corrected[i]) {
                        kanaOnly << correctedSurfaces[i];  // DB補正読み
                        kanaOnlySurfaces << surfaces[i];
                    } else if (i < mecabKanas.size()
                               && !mecabKanas[i].isEmpty()
                               && mecabKanas[i] != QStringLiteral("×")) {
                        kanaOnly << mecabKanas[i];          // MeCab 読み
                        kanaOnlySurfaces << surfaces[i];
                    } else if (i < mecabKanas.size() && mecabKanas[i].isEmpty()) {
                        // Juman++ combined補正でクリアされたスロット: スキップ（読みは前トークンに吸収済み）
                    } else {
                        kanaOnly << surfaces[i];            // 未知語(×): 表層形のまま
                        kanaOnlySurfaces << surfaces[i];
                    }
                }
                ttsEntry.correctedKana = kanaOnly.join(u' ');
            } else {
                // DB補正なし: MeCab 読みが全トークン揃っている（×なし）なら MeCab を優先
                // VoiceVox predictKana は漢字の音読み/訓読みを誤ることがある（例: 回し→カイシ）
                bool mecabComplete = !mecabKanas.isEmpty();
                for (int i = 0; i < surfaces.size() && mecabComplete; ++i) {
                    if (!reKanji.match(surfaces[i]).hasMatch()) continue;  // 漢字含むトークンのみ検査
                    if (i >= mecabKanas.size()
                        || mecabKanas[i].isEmpty()
                        || mecabKanas[i] == QStringLiteral("×")) {
                        mecabComplete = false;
                    }
                }
                if (mecabComplete && !mecabKanas.join(QString()).trimmed().isEmpty()) {
                    // MeCab 読みでフルカナ化（VoiceVox 誤読を上書き）
                    QStringList kanaOnly;
                    for (int i = 0; i < surfaces.size(); ++i) {
                        if (i < mecabKanas.size() && !mecabKanas[i].isEmpty()
                            && mecabKanas[i] != QStringLiteral("×")) {
                            kanaOnly << mecabKanas[i];
                            kanaOnlySurfaces << surfaces[i];
                        } else if (i < mecabKanas.size() && mecabKanas[i].isEmpty()) {
                            // Juman++ combined補正でクリアされたスロット: スキップ（読みは前トークンに吸収済み）
                        } else {
                            kanaOnly << surfaces[i];
                            kanaOnlySurfaces << surfaces[i];
                        }
                    }
                    ttsEntry.correctedKana = kanaOnly.join(u' ');
                } else {
                    ttsEntry.correctedKana = entry.voicevoxKana;  // 未知語あり: VoiceVox kana を使用
                    kanaOnlySurfaces.clear();  // このパスはsurfaceと1:1対応しない
                }
            }
            ttsEntry.dbCorrected   = corrected;
            g_dbResultMap.removeChunk(entry.chunkId);

            // アクセントマーカー（_/'）を生カナから補正後カナへ再挿入
            // ※ 聞こえ方がおかしい場合はこの行をコメントアウトして確認
            if (!entry.voicevoxKanaRaw.isEmpty())
                ttsEntry.correctedKana = reinsertAccentMarkers(entry.voicevoxKanaRaw, ttsEntry.correctedKana, kanaOnlySurfaces);

            // ─── 読み解析ログ ────────────────────────────────────────
            if (ProfileManager::instance().settings().other.showReadingLog) {
                // 表層形スペース区切り（＝MeCab分かち書き）
                logQueue.push(QString("【読み】%1").arg(entry.originalText));
                // MeCab 読み（境界補正済み）
                logQueue.push(QString("  MeCab:    %1").arg(ttsEntry.mecabKana));
                // Juman++ 補正ログ: entry.mecabKana(補正前) vs ttsEntry.mecabKana(補正後) のトークン差分
                {
                    const QStringList origKanas = entry.origMecabKana.split(u' ');
                    const QStringList newKanas  = ttsEntry.mecabKana.split(u' ');
                    const QStringList surfs     = entry.originalText.split(u' ', Qt::SkipEmptyParts);
                    for (int ji = 0; ji < origKanas.size() && ji < newKanas.size(); ++ji) {
                        if (origKanas[ji] != newKanas[ji] && !newKanas[ji].isEmpty()) {
                            QString surf = (ji < surfs.size()) ? surfs[ji] : QString("?");
                            logQueue.push(QString("  Juman++:  %1 %2→%3")
                                .arg(surf, origKanas[ji], newKanas[ji]));
                        }
                    }
                }
                // DB補正
                if (!dbCorrectionLog.isEmpty())
                    logQueue.push(QString("  DB補正:   %1").arg(dbCorrectionLog.join("  ")));
                // VoiceVox 生カナ（記号付き）→ 最終カナ
                {
                    const QString vvRaw = entry.voicevoxKanaRaw.isEmpty() ? entry.voicevoxKana : entry.voicevoxKanaRaw;
                    if (ttsEntry.correctedKana == vvRaw)
                        logQueue.push(QString("  VoiceVox: %1").arg(vvRaw));
                    else
                        logQueue.push(QString("  VoiceVox: %1  →  %2").arg(vvRaw, ttsEntry.correctedKana));
                }
                logQueue.push(QString("  最終読み: %1").arg(ttsEntry.correctedKana));
            }
        } else {
            ttsEntry.correctedKana = entry.voicevoxKana;

            // アクセントマーカー（_）を生カナから補正後カナへ再挿入
            if (!entry.voicevoxKanaRaw.isEmpty())
                ttsEntry.correctedKana = reinsertAccentMarkers(entry.voicevoxKanaRaw, ttsEntry.correctedKana);

            // DB補正なし（chunkId=0）でもログを出す
            if (ProfileManager::instance().settings().other.showReadingLog) {
                logQueue.push(QString("【読み】%1").arg(entry.originalText));
                logQueue.push(QString("  MeCab:    %1").arg(ttsEntry.mecabKana));
                {
                    const QStringList origKanas = entry.origMecabKana.split(u' ');
                    const QStringList newKanas  = ttsEntry.mecabKana.split(u' ');
                    const QStringList surfs     = entry.originalText.split(u' ', Qt::SkipEmptyParts);
                    for (int ji = 0; ji < origKanas.size() && ji < newKanas.size(); ++ji) {
                        if (origKanas[ji] != newKanas[ji] && !newKanas[ji].isEmpty()) {
                            QString surf = (ji < surfs.size()) ? surfs[ji] : QString("?");
                            logQueue.push(QString("  Juman++:  %1 %2→%3")
                                .arg(surf, origKanas[ji], newKanas[ji]));
                        }
                    }
                }
                {
                    const QString vvRaw = entry.voicevoxKanaRaw.isEmpty() ? entry.voicevoxKana : entry.voicevoxKanaRaw;
                    logQueue.push(QString("  VoiceVox: %1").arg(vvRaw));
                }
                logQueue.push(QString("  最終読み: %1").arg(ttsEntry.correctedKana));
            }
        }

		while (ttsQueue.full()) {
			outputBackpressure.setWaiting(true);
			if (PlayStateManager::instance().getPlayState() == PlayState::Stop ||
				PlayStateManager::instance().getPlayState() == PlayState::PreStop) {
				fastTextQueue.clear();  // 残っている入力を破棄
				runFlags.fetch_and(~Thread_FastText);
				return;  // 再生停止中なら抜ける
			}
			QThread::msleep(10);
		}
		outputBackpressure.setWaiting(false);
        ttsQueue.push(ttsEntry);
        qDebug() << "[FastTextThread] pushed TtsEntry for line" << ttsEntry.lineNumber;
//        QCoreApplication::processEvents();  // ★ QueuedConnection での slot 呼び出しを処理
//        QThread::msleep(5);
    }
	runFlags.fetch_and(~Thread_FastText);
}
