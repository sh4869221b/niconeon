"""Stage the stale-sample counterexample only in a synthetic QA tree."""
from pathlib import Path

def apply(change,worker):
    change('natural/Trace.hpp','inline bool rescue=false;', 'inline bool rescue=false, alignOpening=false;')
    change('app/main.cpp','Natural::note("startup"); Natural::note("rescue",int(Natural::rescue));',
           '''Natural::alignOpening = qEnvironmentVariable("NICONEON_OPENING") == "window";
    Natural::note("startup"); Natural::note("rescue",int(Natural::rescue));
    Natural::note("alignOpening",int(Natural::alignOpening));''')
    change('comments/CommentTimeline.hpp','#include "filters/FilterEngine.hpp"',
           '#include "filters/FilterEngine.hpp"\n#include <array>')
    change('comments/CommentTimeline.hpp','class CommentTimeline {','''// Metadata only, bounded by the same eight text keys and scan limit.
struct OpeningPlan {
    QStringList keys;
    std::array<qint64,8> first{};
    qint64 from=0, through=-1;
    QStringList select(qint64 target) const {
        if (target<=0 || target<from || target>through)
            return {};
        qsizetype n=0;
        while (n<keys.size() && first[n]<target)
            ++n;
        return keys.first(n);
    }
};

class CommentTimeline {''')
    change('comments/CommentTimeline.hpp','    QStringList restoreKeys(',
           '''    OpeningPlan openingPlan(qint64 sample, const FilterEngine &filters, qsizetype limit) const;
    QStringList restoreKeys(''')
    change('comments/CommentTimeline.cpp','QStringList CommentTimeline::restoreKeys(',
           '''OpeningPlan CommentTimeline::openingPlan(qint64 sample,const FilterEngine &filters,qsizetype limit) const {
    OpeningPlan plan;
    if (sample<=0 || filters.hasRegexFilters() || (limit>0 && limit<16))
        return plan;
    auto it=std::lower_bound(m_comments.cbegin(),m_comments.cend(),sample-15000,
        [](const auto &comment,qint64 position){return comment.atMs<position;});
    if (it==m_comments.cend())
        return plan;
    // For the actual half-open [landing-15000,landing) the first row
    // remains eligible through first.atMs+15000 inclusive. Never use the
    // prefix after that row expires, even if a later text is identical.
    constexpr auto maxTime=std::numeric_limits<qint64>::max();
    plan.from=sample;
    plan.through=it->atMs>maxTime-15000 ? maxTime : it->atMs+15000;
    int scanned=0;
    for (;it!=m_comments.cend() && it->atMs<plan.through;++it) {
        if (scanned++==16) {
            plan.through=it->atMs; // only the boundary time of the 17th
            break;
        }
        if (filters.containsNgUser(it->userId) || plan.keys.contains(it->text))
            continue;
        if (plan.keys.size()==8 || it->text.isEmpty() || it->text.size()>128) {
            // No part of a group straddling the boundary can be selected.
            plan.through=it->atMs;
            break;
        }
        plan.first[plan.keys.size()]=it->atMs;
        plan.keys.append(it->text);
    }
    return plan;
}

QStringList CommentTimeline::restoreKeys(''')
    change('app/CommentService.hpp','#include "comments/NiconicoFetcher.hpp"',
           '#include "comments/NiconicoFetcher.hpp"\n#include "comments/CommentTimeline.hpp"')
    change('app/CommentService.hpp','    const QStringList &openingKeys() const { return m_openingKeys; }',
           '    QStringList openingKeys(qint64 landing) const;')
    change('app/CommentService.hpp','    QStringList m_openingKeys;',
           '''    OpeningPlan m_opening;
    quint64 m_openGeneration=0, m_openRevision=0;
    bool m_openFilterDirty=false, m_smallEmitLimit=false;''')
    change('app/CommentService.cpp','quint64 revision, QStringList keys);\n    void peekDone',
           'quint64 revision, niconeon::OpeningPlan plan);\n    void peekDone')
    change('app/CommentService.cpp','''        QStringList keys;
        if (Natural::lead && m_filters && position>0)
            keys=m_timeline->restoreKeys(position,m_filters->engine());
        Natural::note("material",int(keys.size()),int(position));
        emit opened(generation, source, m_timeline->size(),revision,std::move(keys));''',
           '''        OpeningPlan plan;
        if (Natural::lead && m_filters && position>0) {
            if (Natural::alignOpening)
                plan=m_timeline->openingPlan(position,m_filters->engine(),m_profile.maxEmitPerTick);
            else
                plan.keys=m_timeline->restoreKeys(position,m_filters->engine());
        }
        const auto atSample=Natural::alignOpening ? plan.select(position).size() : plan.keys.size();
        Natural::note("material",int(atSample),int(position));
        Natural::note("openingMetadata",int(plan.keys.size()),int(atSample));
        emit opened(generation, source, m_timeline->size(),revision,std::move(plan));''')
    change('app/CommentService.cpp','''quint64 revision, const QStringList &keys) {
        if (m_control->stopping.load() || generation != m_control->generation.load())''',
           '''quint64 revision, const OpeningPlan &plan) {
        if (m_control->stopping.load() || generation != m_control->generation.load())''')
    change('app/CommentService.cpp','''        if (revision==m_control->revision.load())
            m_openingKeys=keys;
        emit opened(generation, source, count);
        m_openingKeys.clear();''',
           '''        if (revision==m_control->revision.load()) {
            m_opening=plan;
            m_openGeneration=generation;
            m_openRevision=revision;
        }
        emit opened(generation, source, count);
        m_opening={};''')
    change('app/CommentService.cpp','quint64 CommentService::openVideo(',
           '''QStringList CommentService::openingKeys(qint64 landing) const {
    if (!Natural::alignOpening)
        return m_opening.keys;
    if (!m_sessionReady || m_control->stopping.load() || m_openFilterDirty || m_smallEmitLimit ||
        m_openGeneration!=m_control->generation.load() || m_openRevision!=m_control->revision.load())
        return {};
    return m_opening.select(landing);
}

quint64 CommentService::openVideo(''')
    change('app/CommentService.cpp','    m_sessionReady = false;',
           '    m_sessionReady = false;\n    m_openFilterDirty=false;\n    m_opening={};')
    change('app/CommentService.cpp','    m_pendingProfile = profile;',
           '''    m_smallEmitLimit = profile.maxEmitPerTick>0 && profile.maxEmitPerTick<16;
    m_pendingProfile = profile;''')
    for name,arg in [('addNgUser','const QString &id'),('removeNgUser','const QString &id'),
                     ('undoLastNg','const QString &token'),('addRegexFilter','const QString &pattern'),
                     ('removeRegexFilter','qint64 id')]:
        tag=f'bool CommentService::{name}({arg}) {{'
        change('app/CommentService.cpp',tag,tag+'\n    m_openFilterDirty=true;')
    change('app/ApplicationController.cpp','m_danmaku.prepareRestoration(m_service.openingKeys(),1);',
           '''const auto keys=m_service.openingKeys(position);
                Natural::note("openingPick",int(keys.size()),int(position));
                m_danmaku.prepareRestoration(keys,1);''')
    test=worker/'tests/unit/early_contract_test.cpp'
    body=test.read_text(encoding='utf8')
    anchor='    void matchingReservation() {'
    assert body.count(anchor)==1
    test.write_bytes(('#include "natural/Fixture.hpp"\n'+body.replace(anchor,
        Path(__file__).with_name('opening.inc').read_text(encoding='utf8')+'\n'+anchor)).encode())
