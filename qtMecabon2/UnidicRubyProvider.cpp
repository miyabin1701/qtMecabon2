#include "UnidicRubyProvider.h"
#include "mecab.h"
#include "MecabUniDicWrapper.h"
#include <QStringList>
#include <QDebug>

UnidicRubyProvider::UnidicRubyProvider(const QString& dicPath)
    : dictionaryPath_(dicPath), tagger_(nullptr) {}

UnidicRubyProvider::~UnidicRubyProvider() {
    finalize();
}

bool UnidicRubyProvider::initialize() {
	if (dictionaryPath_.isEmpty())
		return false;
	auto& uDwrapper = MecabUniDicWrapper::instance();
    if (!uDwrapper.load("libUdmecab64.dll")) {
        qWarning() << "UniDic辞書のロードに失敗しました:" << dictionaryPath_;
        return false;
    }
//	if ( !uDwrapper.resolve())
//	{	return false;
//	}
	QVector<QByteArray> argStorage;
	QVector<char*> argv;
	uDwrapper.buildArgumentsForModelNew(argStorage, argv);

	model_ = uDwrapper.createModel(argv.size(), argv.data());
    if (!model_)
        return false;

    tagger_ = uDwrapper.createTagger(model_);
    if (!tagger_)
        return false;

    return true;
}

void UnidicRubyProvider::finalize() {
    auto& wrapper = MecabUniDicWrapper::instance();
    if (tagger_) {
        wrapper.mecab_destroy(tagger_);
        tagger_ = nullptr;
    }
    if (model_) {
        wrapper.destroyModel(model_);
        model_ = nullptr;
    }
}

QString UnidicRubyProvider::getReading(const QString& surface) {
    if (!tagger_) return QString();
    auto& wrapper = MecabUniDicWrapper::instance();

	const char* result = wrapper.mecab_sparse_tostr(tagger_, surface.toUtf8().constData());
//    const char* result = tagger_->parse(surface.toUtf8().constData());
    if (!result) return QString();

    QString reading;

    // 1行ごとに処理して読みを抽出
    QStringList lines = QString::fromUtf8(result).split('\n');
    for (const QString& line : lines) {
        if (line == "EOS") break;
        QStringList columns = line.split('\t');
        if (columns.size() >= 2) {
            QStringList features = columns[1].split(',');
            // UNIDICの場合、カナ読みは14列目（13インデックス）
			QString kana;

			if (features.size() > 15 && features[15] != "*") {
				kana = features[15];  // 発音
			} else if (features.size() > 13 && features[13] != "*") {
				kana = features[13];  // カナ
			} else if (features.size() > 10 && features[10] != "*") {
				kana = features[10];  // 読み（音読み・訓読み）
			} else {
				kana = columns[0];  // fallback: 表層形
			}
			reading += kana;
        }
    }

    return reading;
}
