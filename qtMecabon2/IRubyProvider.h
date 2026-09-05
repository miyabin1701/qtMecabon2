#ifndef IRUBYPROVIDER_H
#define IRUBYPROVIDER_H

#include <QString>

class IRubyProvider {
public:
    virtual ~IRubyProvider() = default;

    // 初期化（辞書ロードなど）
    virtual bool initialize() = 0;

    // 終了処理（リソース解放など）
    virtual void finalize() = 0;

    // 読み取得（引数：文節 or 単語）
    virtual QString getReading(const QString& surface) = 0;
};

#endif // IRUBYPROVIDER_H
