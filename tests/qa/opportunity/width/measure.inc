#include "natural/Trace.hpp"
#include "natural/Fixture.hpp"
#include "comments/CommentTimeline.hpp"
#include <QtGui/private/qtextengine_p.h>
#include <QtGui/private/qfontengine_p.h>
#include <QDateTime>
#include <QScreen>
#include <QTextLayout>
#include <QRawFont>
#include <thread>
#include <cstring>
#ifdef Q_OS_WIN
#include <psapi.h>
#endif

namespace {
qint64 entered, qtReady;
struct Counters {
    qint64 wall=0, thread=0, process=0, cycles=0;
    static Counters read() {
        Counters result;
#ifdef Q_OS_WIN
        const auto ns=[](FILETIME t){return qint64(((quint64(t.dwHighDateTime)<<32)|t.dwLowDateTime)*100);};
        FILETIME c{},e{},k{},u{};
        ULONG64 cycles{};
        if (!GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)) qFatal("process accounting");
        result.process=ns(k)+ns(u);
        if (!GetThreadTimes(GetCurrentThread(),&c,&e,&k,&u) ||
            !QueryThreadCycleTime(GetCurrentThread(),&cycles)) qFatal("thread accounting");
        result.thread=ns(k)+ns(u);
        result.cycles=qint64(cycles);
#endif
        result.wall=Natural::now();
        return result;
    }
    QJsonArray delta(const Counters &start) const {
        return {double(wall-start.wall),double(thread-start.thread),
                double(process-start.process),double(cycles-start.cycles)};
    }
};
QJsonArray memory() {
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)))
        qFatal("no memory counters");
    return {double(m.PrivateUsage),double(m.WorkingSetSize),double(m.PeakWorkingSetSize)};
#else
    return {};
#endif
}
void report(const QJsonObject &row) {
    const auto bytes=qCompress(QJsonDocument(row).toJson(QJsonDocument::Compact)).toBase64();
    for (int offset=0;offset<bytes.size();offset+=1000) {
        const QJsonObject part{{"offset",offset},{"length",int(bytes.size())},
            {"value",QString::fromLatin1(bytes.mid(offset,1000))}};
        qInfo().noquote()<<"WIDTH_JSON"<<QJsonDocument(part).toJson(QJsonDocument::Compact);
    }
}

// Only for comparing two runs *inside* the same process, after all timers.
// Do not emit font data, file names, identifiers, or fingerprints.
struct FaceCheck {
    QByteArray exact, legacy;
    QList<QByteArray> merged;
};
FaceCheck runs(const QString &text) {
    QFont f;
    f.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    QTextLayout layout(text,f);
    layout.beginLayout();
    auto line=layout.createLine();
    if (!line.isValid()) return {};
    line.setLineWidth(10000);
    layout.endLayout();
    QCryptographicHash digest(QCryptographicHash::Sha256);
    // QTextLayout merges runs by QFontEngine* and returns QHash::values().
    // QTextLine preserves the actual ordered runs of this one line.
    const auto parts=line.glyphRuns(0,int(text.size()),QTextLayout::RetrieveAll);
    if (parts.empty()) return {};
    for (const auto &run:parts) {
        const auto font=run.rawFont();
        if (!font.isValid()) return {};
        for (const char *tag:{"head","hhea","maxp"}) digest.addData(font.fontTable(tag));
        const auto indexes=run.stringIndexes();
        const qint64 boundary[]{qint64(int(run.flags())),qint64(indexes.size()),qint64(run.glyphIndexes().size())};
        digest.addData(QByteArrayView(reinterpret_cast<const char *>(boundary),sizeof(boundary)));
        digest.addData(QByteArrayView(reinterpret_cast<const char *>(indexes.constData()),indexes.size()*sizeof(qsizetype)));
        const auto glyphs=run.glyphIndexes();
        const auto positions=run.positions();
        if (glyphs.isEmpty() || glyphs.size()!=positions.size()) return {};
        digest.addData(QByteArrayView(reinterpret_cast<const char *>(glyphs.constData()),glyphs.size()*sizeof(quint32)));
        digest.addData(QByteArrayView(reinterpret_cast<const char *>(positions.constData()),positions.size()*sizeof(QPointF)));
    }
    FaceCheck check;
    check.exact=digest.result();
    // Retain the former comparison, plus a permutation test. Only counts
    // and booleans leave this process. No private font assets or digests.
    QCryptographicHash old(QCryptographicHash::Sha256);
    for (const auto &run:layout.glyphRuns()) {
        QCryptographicHash item(QCryptographicHash::Sha256);
        const auto add=[&](QByteArrayView data) { old.addData(data); item.addData(data); };
        for (const char *tag:{"head","hhea","maxp"}) add(run.rawFont().fontTable(tag));
        const auto glyphs=run.glyphIndexes();
        const auto positions=run.positions();
        add(QByteArrayView(reinterpret_cast<const char *>(glyphs.constData()),glyphs.size()*sizeof(quint32)));
        add(QByteArrayView(reinterpret_cast<const char *>(positions.constData()),positions.size()*sizeof(QPointF)));
        check.merged.append(item.result());
    }
    check.legacy=old.result();
    std::sort(check.merged.begin(),check.merged.end());
    return check;
}
QJsonObject profile(const QString &text,bool split) {
    // Split is a cold counterfactual, never injected into the public API run.
    const auto start=Counters::read();
    QFont f;
    f.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    QFontMetrics metrics(f);
    const auto ctor=Counters::read();
    QJsonObject out;
    if (split) {
        const auto height=metrics.height(); // Resolve the default engine and its metrics first.
        const auto primary=Counters::read();
        QStackTextEngine layout(text,f);
        layout.itemize();
        const auto itemized=Counters::read();
        const int count=int(layout.layoutData->items.size());
        if (count<1 || count>32) qFatal("unexpected run count");
        std::array<QFontEngine*,32> engines{};
        for (int i=0;i<count;++i) {
            auto &si=layout.layoutData->items[i];
            engines[i]=layout.fontEngine(si,&si.ascent,&si.descent,&si.leading);
            if (!engines[i]) qFatal("missing engine");
        }
        const auto resolved=Counters::read();
        int multi=0, mapped=0, fallback=0;
        std::array<qint64,32> itemNs{};
        for (int i=0;i<count;++i) {
            const auto &si=layout.layoutData->items.at(i);
            auto engine=engines[i];
            if (engine->type()!=QFontEngine::Multi) continue;
            ++multi;
            QVarLengthGlyphLayoutArray glyphs(128);
            int n=128;
            const auto t=Natural::now();
            const auto rc=engine->stringToCMap(text.constData()+si.position,layout.length(i),&glyphs,
                                                &n,QFontEngine::GlyphIndicesOnly);
            itemNs[i]=Natural::now()-t;
            if (int(rc)<0 || n<1 || n>128) qFatal("incomplete glyph map");
            for (int j=0;j<n;++j) fallback+=int((glyphs.glyphs[j]>>24)!=0);
            mapped+=n;
        }
        const auto cmap=Counters::read();
        // This deliberately repeats warmed lookup in Qt's actual shape().
        for (int i=0;i<count;++i) layout.shape(i);
        const auto shaped=Counters::read();
        const auto width=layout.width(0,int(text.size())).toInt();
        const auto summed=Counters::read();
        QJsonArray items;
        for (int i=0;i<count;++i) items.append(QJsonArray{layout.layoutData->items[i].position,
                                                            layout.length(i),double(itemNs[i])});
        out={{"primary",primary.delta(ctor)},{"height",height},{"itemize",itemized.delta(primary)},
             {"engine",resolved.delta(itemized)},{"map",cmap.delta(resolved)},{"shape",shaped.delta(cmap)},
             {"sum",summed.delta(shaped)},{"measured",width},{"multi",multi},{"mapped",mapped},
             {"fallback",fallback},{"items",items}};
    }
    const auto before=Counters::read();
    const int width=metrics.horizontalAdvance(text);
    const auto end=Counters::read();
    out["public"]=end.delta(before);
    out["ctor"]=ctor.delta(start);
    out["total"]=end.delta(start);
    out["width"]=width;
    return out;
}
} // namespace
