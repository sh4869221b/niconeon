#pragma once
#include "domain/Domain.hpp"
namespace Natural {
// Generated only at the synthetic fetch-completion boundary, and once again
// for an independent GUI raster oracle after all application work has stopped.
inline niconeon::CommentList fixture() {
    niconeon::CommentList rows;
    const auto add = [&](qint64 time, const QString &text) {
        const QString id = QString::number(rows.size()+1);
        rows.push_back({id,time,"u"+id,text});
    };
    const auto mixed = QStringLiteral("日本語 e\u0301 العربية 👩‍💻 0");
    add(0,mixed);
    add(0,mixed);
    for (int i=1; i<=9; ++i)
        add(i*1000/3,QStringLiteral("日常コメント %1").arg(i));
    add(23500,QStringLiteral("再開 α שלום"));
    add(24000,QStringLiteral("再開 β हिन्दी"));
    for (int i=0; i<12; ++i)
        add(26500,QStringLiteral("初見%1 ไทย 한글").arg(i));
    return rows;
}
} // namespace Natural
