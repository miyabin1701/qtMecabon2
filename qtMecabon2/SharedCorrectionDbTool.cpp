#include "SharedCorrectionDb.h"

#include <QCoreApplication>
#include <QTextStream>

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    SharedCorrectionDbResult result;
    bool ok = false;
    if (args.size() == 4 && args[1] == QStringLiteral("export"))
        ok = SharedCorrectionDb::exportDistributable(args[2], args[3], &result);
    else if (args.size() == 4 && args[1] == QStringLiteral("import-new"))
        ok = SharedCorrectionDb::importNewRules(args[2], args[3], &result);
    else if (args.size() == 3 && args[1] == QStringLiteral("audit"))
        ok = SharedCorrectionDb::auditDistributable(args[2], &result);
    else {
        QTextStream(stderr) << "usage: shared_correction_db_tool export <source> <output>\n"
                            << "       shared_correction_db_tool import-new <shared> <local>\n"
                            << "       shared_correction_db_tool audit <db>\n";
        return 2;
    }
    QTextStream stream(ok ? stdout : stderr);
    stream << (ok ? "OK" : "ERROR") << " readings=" << result.readingCount
           << " links=" << result.linkCount << " statistics=" << result.statisticsCount
           << " imported=" << result.importedCount << " kept=" << result.keptLocalCount;
    if (!result.error.isEmpty()) stream << " message=" << result.error;
    stream << Qt::endl;
    return ok ? 0 : 1;
}
