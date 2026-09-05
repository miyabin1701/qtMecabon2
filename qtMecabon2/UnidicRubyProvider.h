#ifndef UNIDICRUBYPROVIDER_H
#define UNIDICRUBYPROVIDER_H

#include "IRubyProvider.h"
#include "mecab.h"
#include <QString>
#include <memory>

class UnidicRubyProvider : public IRubyProvider {
public:
    UnidicRubyProvider(const QString& dicPath);
    ~UnidicRubyProvider();

    bool initialize() override;
    void finalize() override;
    QString getReading(const QString& surface) override;

private:
    QString dictionaryPath_;
    mecab_model_t* model_ = nullptr;
    mecab_t* tagger_ = nullptr;
};

#endif // UNIDICRUBYPROVIDER_H
