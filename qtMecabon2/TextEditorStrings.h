#ifndef TEXT_EDITOR_STRINGS_H
#define TEXT_EDITOR_STRINGS_H

#include <QString>
#include <functional>

struct TextEditorStrings {
    const QString findReplace       = "検索と置換";
    const QString searchOnly        = "検索";
    const QString replaceOnly       = "置換";
    const QString replaceAll        = "すべて置換";
    const QString next              = "次を検索";
    const QString previous          = "前を検索";
    const QString popupFindReplace  = "検索と置換...";
    const QString popupGotoLine     = "指定行へ移動...";
    const QString save              = "上書き保存";
    const QString saveAs            = "名前を付けて保存...";
    const QString cut        = "切り取り";
    const QString copy       = "コピー";
    const QString paste      = "貼り付け";
    const QString selectAll  = "すべて選択";

    std::function<QString(int)> replaceResult = [](int n) {
        return QString(" - %1 件置換しました").arg(n);
    };

    std::function<QString(int)> replaceDoneMessage = [](int n) {
        return QString("%1 件置換しました。").arg(n);
    };
};

// グローバル参照用（実体は cpp 側に置く）
//extern const TextEditorStrings STR;
extern const TextEditorStrings g_editor_strings;

#endif // TEXT_EDITOR_STRINGS_H
