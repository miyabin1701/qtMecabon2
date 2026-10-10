#pragma once

#include <QString>

struct SharedCorrectionDbResult {
    int readingCount = 0;
    int linkCount = 0;
    int statisticsCount = 0;
    int importedCount = 0;
    int keptLocalCount = 0;
    QString listPath;
    QString error;
};

class SharedCorrectionDb {
public:
    // 原文を含む可能性があるテーブルをコピーせず、許可した実行用データだけで
    // 新しい共有DBを生成する。既存のsourceDbは読み取り専用で扱う。
    static bool exportDistributable(const QString& sourceDbPath,
                                    const QString& outputDbPath,
                                    SharedCorrectionDbResult* result = nullptr);

    // 共有DBに許可外テーブル・原文系列がないこととSQLite整合性を検査する。
    static bool auditDistributable(const QString& dbPath,
                                   SharedCorrectionDbResult* result = nullptr);

    // 監査済み共有DBから、ローカルに存在しないsurface+readingだけを追加する。
    // 既存ルールとその文脈条件は上書きしない。
    static bool importNewRules(const QString& sharedDbPath,
                               const QString& localDbPath,
                               SharedCorrectionDbResult* result = nullptr);
};
