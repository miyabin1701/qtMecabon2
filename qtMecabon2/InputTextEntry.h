#ifndef INPUTTEXTENTRY_H
#define INPUTTEXTENTRY_H

#include <QString>

struct InputTextEntry {
    int lineNumber;
    QString originalText;  // GUIから受け取る1行の文章
};

#endif // INPUTTEXTENTRY_H
