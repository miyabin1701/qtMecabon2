#include <QStringList>
#include <QMap>

QString getReadingsJumanpp(const QString& src);
QString getRawOutputJumanpp(const QString& src);
// surface → reading リストのマップ（トークン単位照合用、@行の代替候補も含む）
QMap<QString, QStringList> getJumanppTokenMap(const QString& src);
QMap<QString, QStringList> getJumanppTokenMap(const QString& src, bool lowPriority);
